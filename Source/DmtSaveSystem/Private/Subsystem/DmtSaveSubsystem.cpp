// Copyirght DMTesseract. All rights reserved.


#include "Subsystem/DmtSaveSubsystem.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Interface/DmtSaveInterface.h"
#include "Interface/DmtPersistentActor.h"
#include "Interface/DmtDynamicLevelActor.h"
#include "WorldPartition/WorldPartitionSubsystem.h"
#include "Engine/LevelStreaming.h"
#include "PlatformFeatures.h"
#include "Engine/LevelBounds.h"
#include <Serialization/ObjectAndNameAsStringProxyArchive.h>
#include <SaveGameSystem.h>

DEFINE_LOG_CATEGORY(LogSaveSubsystem);

void UDmtSaveSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);

    // Handles loading the caches for the current level as early as possible.
    FCoreUObjectDelegates::PreLoadMap.AddUObject(
        this, &UDmtSaveSubsystem::OnPreLoadMap
    );

    // Grab a ptr to the current world as soon as its available.
//    FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(
 //       this, &UDmtSaveSubsystem::OnPostLoadMap
  //  );

    FWorldDelegates::OnPostWorldInitialization.AddUObject(this, &UDmtSaveSubsystem::OnPostLoadMap);

    // Delegate when cells or streaming levels are loaded. 
    FWorldDelegates::LevelAddedToWorld.AddUObject(this, &UDmtSaveSubsystem::OnLevelAdded);

    // bind the cleanup event
    FWorldDelegates::OnWorldCleanup.AddUObject(this, &UDmtSaveSubsystem::HandleWorldCleanup);

 
    
    GetMetaDataSave(); // ensure the metadata file exists as early as possible.
    
    GlobalSaveCache.Reset();
    LocalSaveCache.Reset();
}

void UDmtSaveSubsystem::HandleWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources)
{
    if (World)
    {
        if (AddActorDelegateHandle.IsValid())
        {          
            World->RemoveOnActorSpawnedHandler(AddActorDelegateHandle);
            AddActorDelegateHandle.Reset();
        }

        if (RemoveActorDelegateHandle.IsValid())
        {
            World->RemoveOnActorDestroyedHandler(RemoveActorDelegateHandle);
            RemoveActorDelegateHandle.Reset();
        }
    }
}

void UDmtSaveSubsystem::HandleActorSpawned(AActor* Actor)
{
    if (Actor && Actor->Implements<UDmtSaveInterface>())
    {
            TryRestoreActor(Actor);
    }
}

void UDmtSaveSubsystem::HandleActorRemoved(AActor* Actor)
{

    // if the entire world is being torn down then we explicitly don't cache here, as it will become irrelevant very soon and is a performance waste.
    // any persistent data that needs to be stored by this point should already have been written to disk.
    if (!Actor->GetWorld() || Actor->GetWorld()->bIsTearingDown) return;


    if (Actor && Actor->Implements<UDmtSaveInterface>())
    {
        // dont cache actors that are flagged DESTROY, because they've already been cached in their "final" state, and would just be causing redundant cache calls.
        ESaveActorRestoreState RestoreState = IDmtSaveInterface::Execute_GetSaveRestoreState(Actor);
        if (RestoreState == ESaveActorRestoreState::DESTROY) {
            return;
        }

        CacheActor(Actor);
    }
}

void UDmtSaveSubsystem::ReifyDynamicActorsInArea(FVector ViewLocation, float Radius)
{
    FScopeLock Lock(&SaveCacheMutex);

    const float RadiusSq = FMath::Square(Radius);

    for (auto It = SpawnedActorCache.CreateIterator(); It; ++It)
    {
        FSaveActorDataChain& Chain = It.Value();

        //  Pre-Check: Skip if alive, destroyed, or invalid class
        if (Chain.RestoreState == ESaveActorRestoreState::DESTROY || Chain.bIsCurrentlySpawned || Chain.ActorClass.IsNull())
        {
            continue;
        }

        // Distance Check 
        if (FVector::DistSquared(ViewLocation, Chain.ActorTransform.GetLocation()) <= RadiusSq)
        {
            TSubclassOf<AActor> ActorClass = Chain.ActorClass.LoadSynchronous();
            if (!ActorClass) continue;

            //Mark as spawned before the call to prevent race conditions during FinishSpawning.
            Chain.bIsCurrentlySpawned = true;

            FActorSpawnParameters Params;
            Params.Name = FName(It.Key().ToString());
            Params.bNoFail = true;

            // we defer the spawn so we can set the FGUID on the instance before TryRestoreActor gets invoked.
            AActor* NewActor = GetWorld()->SpawnActorDeferred<AActor>(
                ActorClass,
                Chain.ActorTransform,
                nullptr,
                nullptr,
                ESpawnActorCollisionHandlingMethod::AlwaysSpawn
            );

            if (NewActor)
            {
                if (NewActor->Implements<UDmtDynamicLevelActor>())
                {
                    IDmtDynamicLevelActor::Execute_SetActorSaveId(NewActor, It.Key());
                }
                NewActor->FinishSpawning(Chain.ActorTransform);
            }
            else
            {
                // Fallback: If spawn failed for some reason, allow it to try again next sweep
                Chain.bIsCurrentlySpawned = false;
            }
        }
    }
}

void UDmtSaveSubsystem::Deinitialize()
{
    FCoreUObjectDelegates::PreLoadMap.RemoveAll(this);
    FWorldDelegates::LevelAddedToWorld.RemoveAll(this);
    FWorldDelegates::OnPostWorldInitialization.RemoveAll(this);

    if (ActiveWorld && !ActiveWorld->bIsTearingDown)
    {
        if (AddActorDelegateHandle.IsValid()) ActiveWorld->RemoveOnActorSpawnedHandler(AddActorDelegateHandle);
        if (RemoveActorDelegateHandle.IsValid()) ActiveWorld->RemoveOnActorDestroyedHandler(RemoveActorDelegateHandle);
    }

    AddActorDelegateHandle.Reset();
    RemoveActorDelegateHandle.Reset();

    Super::Deinitialize();
}

void UDmtSaveSubsystem::OnPreLoadMap(const FString& MapName)
{
    ActiveMapName = MapName;

    FScopeLock Lock(&SaveCacheMutex); // lock the save cache while we swap the data for the new level.

    LocalSaveCache.Reset();
    SpawnedActorCache.Reset();

    if (const FSaveLevelData* LevelData =
        LoadedSaveFile->LevelData.Find(MapName))
    {
        LocalSaveCache = LevelData->LevelActorData; // load the editor placed level actors into cache
        SpawnedActorCache = LevelData->SpawnedActors; // load the runtime spawned level actors into cache

        // Reset all spawned states for spawned actors, since they definitely cannot be spawned yet.
        for (auto It = SpawnedActorCache.CreateIterator(); It; ++It)
        {
            It->Value.bIsCurrentlySpawned = false;
        }    
    }
}

void UDmtSaveSubsystem::OnPostLoadMap(UWorld* World, const UWorld::InitializationValues IValues)
{
    if (!World || !World->IsGameWorld()) return;

    ActiveWorld = World;
    UE_LOG(LogSaveSubsystem, Log, TEXT("Active World updated"));   
    
    GetMetaDataSave(); // reinitialize the metadata save to ensure its up to date

    // Register On Spawned delegate
    FOnActorSpawned::FDelegate SpawnDelegate = FOnActorSpawned::FDelegate::CreateUObject(this, &UDmtSaveSubsystem::HandleActorSpawned);
    World->AddOnActorSpawnedHandler(SpawnDelegate);

    // Register on Destroyed delegate
    FOnActorDestroyed::FDelegate DestroyedDelegate = FOnActorDestroyed::FDelegate::CreateUObject(this, &UDmtSaveSubsystem::HandleActorRemoved);
    World->AddOnActorDestroyedHandler(DestroyedDelegate);
    
    for (ULevel* Level : ActiveWorld->GetLevels())
    {
        for (AActor* Actor : Level->Actors)
        {
            if (IsValid(Actor)) TryRestoreActor(Actor);
        }
    }

}

bool UDmtSaveSubsystem::InitialiseNewGame(USaveGame*& NewSave)
{
    LoadedSaveFile = NewObject<UDmtSaveGame>(GetTransientPackage());
    return true;
}

bool UDmtSaveSubsystem::SaveCheckpoint(const FString CheckpointName)
{
    LastCheckpointName = CheckpointName;
    
    // async cache actors, spreading over frames to avoid hitching, then write to disk on a background thread.
    UpdateCacheFromLiveActorsAsync([this]()
    {
        FSaveCacheSnapshot Snapshot = CopyCaches();
        SaveSnapshotToDisk(Snapshot);
    });
	
    return true;
}

void UDmtSaveSubsystem::OnLevelAdded(ULevel* InLevel, UWorld* InWorld)
{
    if (InWorld != GetWorld()) return;

    FBox Bounds(ForceInit);

    // If World Partition is active, we can often pull the bounds from the Level's 
    // internal data or the LevelBounds actor if it exists.
    if (ALevelBounds* BoundsActor = InLevel->LevelBoundsActor.Get())
    {
       Bounds = BoundsActor->GetComponentsBoundingBox();
    }
    else 
    {
        // Fallback: If no BoundsActor, calculate from the actors actually in the level.
        // We only do this once when the level is added.
        for (AActor* Actor : InLevel->Actors)
        {
            if (Actor && IsValid(Actor))
            {
                Bounds += Actor->GetComponentsBoundingBox();
            }
        }
    }    
    
    if (Bounds.IsValid)
    {
        ReifyDynamicActorsInArea(Bounds.GetCenter(), Bounds.GetExtent().Size());
    }
}

bool UDmtSaveSubsystem::HasActorMigrated(AActor* Actor)
{
    if (!IsValid(Actor) || !ActiveWorld || !ActiveWorld->GetWorldPartition())
    {
        return false;
    }

    ULevel* ActorLevel = Actor->GetLevel();
    if (!ActorLevel || ActorLevel == ActiveWorld->PersistentLevel)
    {
        return false; // Not spatially loaded
    }

    ALevelBounds* BoundsActor = ActorLevel->LevelBoundsActor.Get();
    if (!BoundsActor)
    {
        return false;
    }

    const FBox CellBounds = BoundsActor->GetComponentsBoundingBox();
    return CellBounds.IsValid && !CellBounds.IsInsideOrOn(Actor->GetActorLocation());
}


void UDmtSaveSubsystem::CacheActor(AActor* Actor)
{
    if (Actor->Implements<UDmtSaveInterface>())
    {
        if (!SharedPacket)
        {
            SharedPacket = NewObject<UDmtSaveDataPacket>(GetTransientPackage());
        }

        SharedPacket->DataChain.DataLayers.Reset();

        if (!ActiveWorld) return;

        ULevel* PersistentLevel = ActiveWorld->PersistentLevel;

        FSaveActorDataChain DataChain; 
        DataChain.RestoreState = IDmtSaveInterface::Execute_GetSaveRestoreState(Actor);
        DataChain.bIsSpatiallyLoaded = Actor->GetLevel() != PersistentLevel;
        DataChain.bIsCurrentlySpawned = !Actor->IsActorBeingDestroyed() && !Actor->IsPendingKillPending();

        if (DataChain.RestoreState != ESaveActorRestoreState::DESTROY)
        {
            IDmtSaveInterface::Execute_SerializeActor(Actor, SharedPacket);
        }
        
        DataChain.DataLayers = MoveTemp(SharedPacket->DataChain.DataLayers); // steal the data
        
        // persistent saveable actors. 
        if (Actor->Implements<UDmtPersistentActor>())
        {
            FScopeLock Lock(&SaveCacheMutex);

            FName PersistentName = IDmtPersistentActor::Execute_GetPersistentName(Actor);
            GlobalSaveCache.Emplace(PersistentName, MoveTemp(DataChain));
            return;
        }

        // Determine Identity (ID)
        FGuid ActorID;
        const bool bIsSpawnedAtRuntime = !Actor->IsPackageExternal();

        if (Actor->Implements<UDmtDynamicLevelActor>())
        {
            ActorID = IDmtDynamicLevelActor::Execute_GetActorSaveId(Actor);
        }
        else
        {
            // Deterministic ID for Level-Placed Actors
            ActorID = GetOrGenerateStableActorID(Actor);
        }

        // Handle migrating placed actors. 
        const bool bAlreadyMigrated = LocalSaveCache.Contains(ActorID) &&
            LocalSaveCache[ActorID].RestoreState == ESaveActorRestoreState::DESTROY;

        const bool bHasMigrated = !bIsSpawnedAtRuntime &&
            DataChain.bIsSpatiallyLoaded &&
            !bAlreadyMigrated &&  // If tombstone exists, we've already handled it previously.
            HasActorMigrated(Actor);
        {
            FScopeLock Lock(&SaveCacheMutex);

            // If it's a dynamic spawn or if it has wandered away from its home cell
            if (bIsSpawnedAtRuntime || bHasMigrated)
            {

                // It goes in the Manual Spawn bucket
                SpawnedActorCache.Emplace(ActorID, MoveTemp(DataChain));       

                // If it migrated, we kill the original package version
                if (bHasMigrated)
                {
                    FSaveActorDataChain Tombstone;
                    Tombstone.RestoreState = ESaveActorRestoreState::DESTROY;
                    LocalSaveCache.Emplace(ActorID, MoveTemp(Tombstone));
                }
            }
            else
            {
                // Standard Placed Actor: Stays in the Level bucket
                LocalSaveCache.Emplace(ActorID, MoveTemp(DataChain));
            }
        }
    }
}

void UDmtSaveSubsystem::TryRestoreActor(AActor* Actor)
{

    if (!Actor || !Actor->Implements<UDmtSaveInterface>())
        return;

    if (!SharedPacket)
    {
        SharedPacket = NewObject<UDmtSaveDataPacket>(GetTransientPackage());
    }

    SharedPacket->DataChain.DataLayers.Reset();
    SharedPacket->DataChain.RestoreState = ESaveActorRestoreState::DEFAULT;

    bool bDataFound = false;

    // lock scope 
    {
        FScopeLock Lock(&SaveCacheMutex);

        // if its persistent, grab the data from the persistent cache
        if (Actor->Implements<UDmtPersistentActor>())
        {
            const FName Key = IDmtPersistentActor::Execute_GetPersistentName(Actor);
            if (FSaveActorDataChain* Data = GlobalSaveCache.Find(Key))
            {
                SharedPacket->DataChain.DataLayers = Data->DataLayers;
                SharedPacket->DataChain.RestoreState = Data->RestoreState;
                bDataFound = true;
            }
        }
        else
        {
            const FGuid Guid = GetOrGenerateStableActorID(Actor);
            const bool bIsEnginePlaced = Actor->IsPackageExternal();
            
            if (!Guid.IsValid())
            {
                UE_LOG(LogSaveSubsystem, Error, TEXT("An Invalid FGUID was retrieved for actor %s when trying to restore. Are they setup properly?"), *Actor->GetName());
                return;
            }

            if (bIsEnginePlaced)
            {
                // look for the actor in the local level data (placed actor)
                if (FSaveActorDataChain* Data = LocalSaveCache.Find(Guid))
                {
                    SharedPacket->DataChain.DataLayers = Data->DataLayers;
                    SharedPacket->DataChain.RestoreState = Data->RestoreState;
                    bDataFound = true;
                }
               
            }
            else if (Actor->Implements<UDmtDynamicLevelActor>())
            {
                if (FSaveActorDataChain* SpawnedActorData = SpawnedActorCache.Find(Guid))
                {
                    SharedPacket->DataChain.DataLayers = SpawnedActorData->DataLayers;
                    SharedPacket->DataChain.RestoreState = SpawnedActorData->RestoreState;
                    bDataFound = true;
                }
            }
        }
    } // released lock

  
    // if the actor is explicitly marked to be destroyed, destroy it now.
    if (SharedPacket->DataChain.RestoreState == ESaveActorRestoreState::DESTROY)
    {
        Actor->Destroy();
        return;
    } 
    
    // if its flagged for restore then give it the chance to deserialize data.
    if (bDataFound&& SharedPacket->DataChain.RestoreState == ESaveActorRestoreState::RESTORE)
    {
        IDmtSaveInterface::Execute_DeserializeActor(Actor, SharedPacket);
        return;
    }

    // Do not restore (ESaveActorRestoreState == DEFAULT or there's no save data)
}

bool UDmtSaveSubsystem::LoadGameSlot(const FString SlotName, FString& _LastMapName, FString& _LastCheckpointName)
{
    const int32 UserIndex = GetCurrentUserIndex();
    ISaveGameSystem* SaveSystem = IPlatformFeaturesModule::Get().GetSaveGameSystem();

    if (!SaveSystem || !SaveSystem->DoesSaveGameExist(*SlotName, UserIndex))
    {
        return false;
    }

    TArray<uint8> RawBuffer;
    if (SaveSystem->LoadGame(false, *SlotName, UserIndex, RawBuffer))
    {
        // 1. Create the object instance
        UDmtSaveGame* NewLoadedFile = NewObject<UDmtSaveGame>(GetTransientPackage());

        // 2. Deserialize the raw bytes into the object
        FMemoryReader Reader(RawBuffer, true);
        FObjectAndNameAsStringProxyArchive Ar(Reader, false);
        NewLoadedFile->Serialize(Ar);

        // 3. Update Caches under Lock
        {
            FScopeLock Lock(&SaveCacheMutex);
            LoadedSaveFile = NewLoadedFile;

            GlobalSaveCache = LoadedSaveFile->GlobalData;
            _LastMapName = LoadedSaveFile->LastMapName;
            _LastCheckpointName = LoadedSaveFile->LastCheckpointName;
            // Note: We don't fill LocalSaveCache here because that happens 
            // in OnPreLoadMap when the actual level starts loading.
            LocalSaveCache.Reset();
            SpawnedActorCache.Reset();
        }

        return true;
    }

    return false;
}

UDmtSaveMetaData* UDmtSaveSubsystem::GetMetaDataSave()
{
    if (LoadedSaveMetaData) return LoadedSaveMetaData;

    ISaveGameSystem* SaveSystem = IPlatformFeaturesModule::Get().GetSaveGameSystem();
    TArray<uint8> RawBuffer;

    if (SaveSystem && SaveSystem->DoesSaveGameExist(*MetaDataSaveFileName, GetCurrentUserIndex()))
    {
        if (SaveSystem->LoadGame(false, *MetaDataSaveFileName, GetCurrentUserIndex(), RawBuffer))
        {
            UDmtSaveMetaData* NewMeta = Cast<UDmtSaveMetaData>(UGameplayStatics::CreateSaveGameObject(UDmtSaveMetaData::StaticClass()));
            FMemoryReader Reader(RawBuffer, true);
            FObjectAndNameAsStringProxyArchive Ar(Reader, false);
            NewMeta->Serialize(Ar);

            LoadedSaveMetaData = NewMeta;
            return LoadedSaveMetaData;
        }
    }

    // Fallback: Create New
    LoadedSaveMetaData = Cast<UDmtSaveMetaData>(UGameplayStatics::CreateSaveGameObject(UDmtSaveMetaData::StaticClass()));
    // We don't save immediately here; let the next Checkpoint call handle it, or call SaveMetaData()
    return LoadedSaveMetaData;
}

void UDmtSaveSubsystem::UpdateGameProgressMetaData(const FInstancedStruct Data, const bool bWriteToDisk)
{
    check(LoadedSaveMetaData);

    LoadedSaveMetaData->SetMetaData(Data);

    if (bWriteToDisk)
    {
        UGameplayStatics::SaveGameToSlot(LoadedSaveMetaData, MetaDataSaveFileName, GetCurrentUserIndex());
    }
}

void UDmtSaveSubsystem::CreateSaveMetaData(const FString SlotName)
{
    if (!LoadedSaveMetaData) return;

    {
        FScopeLock Lock(&SaveMetaDataMutex);
        CreateSaveMetaData_Internal(SlotName);
    }
}

void UDmtSaveSubsystem::CreateSaveMetaData_Internal(const FString& SlotName)
{
    if (!LoadedSaveMetaData) return;

    FSaveMetaDataEntry NewEntry;
    NewEntry.Filename = SlotName;
    NewEntry.Timestamp = FDateTime::Now();
    NewEntry.Thumbnail = FSaveThumbnail(); // currently no thumbnail implementation!

    LoadedSaveMetaData->NewSaveFile(NewEntry);
}

bool UDmtSaveSubsystem::DeleteSaveFile(const FString& Filename)
{
    return UGameplayStatics::DeleteGameInSlot(Filename, GetCurrentUserIndex());
}

FGuid UDmtSaveSubsystem::GetOrGenerateStableActorID(AActor* Actor)
{
    if (!Actor) return FGuid();

    /* World Partition actors can be automatically generated due to their unique Path Name guarantee. */
    // generate hash from a stable path unique to an actor that's placed in WP. this is collision resistant and safe for WP actors.
    if (Actor->IsPackageExternal())
    {
        return FGuid::NewGuidFromHash(FBlake3Hash(Actor->GetPathName()));
    }

    /* If the level doesn't use world partition, or the actor is spawned at runtime, then actors need to provide their own FGuid via the interface */
    if (Actor->Implements<UDmtDynamicLevelActor>())
    {
        return IDmtDynamicLevelActor::Execute_GetActorSaveId(Actor);
    }

    UE_LOG(LogSaveSubsystem, Log, TEXT("Save System attempted to identify an incompatible Actor: %s. Placed actors must be in World Partition (External Package) or implement UDmtDynamicLevelActor and return a valid FGuid."), *Actor->GetPathName());
    return FGuid();
}

void UDmtSaveSubsystem::UpdateCacheFromLiveActors()
{
    for (TActorIterator<AActor> It(GetWorld()); It; ++It)
    {
        AActor* Actor = *It;
        CacheActor(Actor);
    }
}

void UDmtSaveSubsystem::UpdateCacheFromLiveActorsAsync(TFunction<void()> OnComplete)
{
    struct FLocalState
    {
        TActorIterator<AActor> It;
        int32 Budget;
        TFunction<void()> Callback;

        // Explicit constructor - TActorIterator needs a world
        FLocalState(UWorld* World, int32 InBudget, TFunction<void()> InCallback)
            : It(World)
            , Budget(InBudget)
            , Callback(MoveTemp(InCallback))
        {
        }
    };

    if (!ActiveWorld)
    {
        UE_LOG(LogSaveSubsystem, Warning, TEXT("Warning. ActiveWorld invalid when trying to save."));
        return;
    }
    auto State = MakeShared<FLocalState>(ActiveWorld, 50, MoveTemp(OnComplete));
  
    FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
        [this, State](float DeltaTime) -> bool
        {
            int32 Processed = 0;
            while (State->It && Processed++ < State->Budget)
            {
                CacheActor(*State->It);
                ++State->It;
            }

            if (!State->It)
            {
                State->Callback(); 
                return false;
            }
            return true;
        }
    ));
}

FSaveCacheSnapshot UDmtSaveSubsystem::CopyCaches()
{
    FSaveCacheSnapshot Snapshot;

    {
        FScopeLock Lock(&SaveCacheMutex);
        Snapshot.Local = LocalSaveCache;
        Snapshot.Global = GlobalSaveCache;
        Snapshot.LocalSpawned = SpawnedActorCache;
    }

    return Snapshot;
}

bool UDmtSaveSubsystem::SaveSnapshotToDisk(FSaveCacheSnapshot& Snapshot)
{
    if (!LoadedSaveFile) return false;

    OnSaveStarted.Broadcast();

    const FString FileName = GenerateSaveFilename();
    const int32 UserIndex = GetCurrentUserIndex();

    TArray<uint8> ObjectBytes;
    TArray<uint8> MetaBytes;

    {
        FScopeLock Lock(&SaveFileMutex);

        FSaveLevelData LevelData;
        LevelData.LevelActorData = Snapshot.Local;
        LevelData.SpawnedActors = Snapshot.LocalSpawned;

        LoadedSaveFile->LevelData.Add(ActiveMapName, LevelData);
        LoadedSaveFile->GlobalData = Snapshot.Global;
        LoadedSaveFile->LastMapName = UWorld::RemovePIEPrefix(ActiveWorld->GetMapName());
        LoadedSaveFile->LastCheckpointName = LastCheckpointName;
        LoadedSaveFile->bIsNewGame = false;

        // blob the save file
        FMemoryWriter MemoryWriter(ObjectBytes, true);
        FObjectAndNameAsStringProxyArchive Ar(MemoryWriter, false);
        LoadedSaveFile->Serialize(Ar);
    }

    {
        FScopeLock Lock(&SaveMetaDataMutex);

        // blob the meta file
        CreateSaveMetaData_Internal(FileName);
        FMemoryWriter MetaMemoryWriter(MetaBytes, true);
        FObjectAndNameAsStringProxyArchive MAr(MetaMemoryWriter, false);
        LoadedSaveMetaData->Serialize(MAr);
    }

    TWeakObjectPtr<UDmtSaveSubsystem> WeakThis(this);
    ISaveGameSystem* SaveSystem = IPlatformFeaturesModule::Get().GetSaveGameSystem();

    AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, 
        [
            WeakThis, 
            SaveBlob = MoveTemp(ObjectBytes), 
            MetaBlob = MoveTemp(MetaBytes), 
            MetaFileName = MetaDataSaveFileName, 
            FileName, 
            UserIndex,
            SaveSystem
        ]() mutable    
        {
         
            bool bSaveFileSuccess = false;
            bool bMetaFileSuccess = false;
            if (SaveSystem)
            {
                bSaveFileSuccess = SaveSystem->SaveGame(false, *FileName, UserIndex, SaveBlob);
                bMetaFileSuccess = SaveSystem->SaveGame(false, *MetaFileName, UserIndex, MetaBlob);
            }

            AsyncTask(ENamedThreads::GameThread, [WeakThis, bSuccess = bSaveFileSuccess && bMetaFileSuccess]()
            {
                if (WeakThis.IsValid())
                    WeakThis->OnSaveComplete.Broadcast(bSuccess);
            });
        });

    return true;
}

bool UDmtSaveSubsystem::SaveMetaData()
{
    if (!LoadedSaveMetaData) return false;

    {
        FScopeLock Lock(&SaveMetaDataMutex);

        ManageMetaData();

        UGameplayStatics::AsyncSaveGameToSlot(LoadedSaveMetaData, MetaDataSaveFileName, GetCurrentUserIndex());
    }

    return true;
}

void UDmtSaveSubsystem::ManageMetaData()
{
    if (!LoadedSaveMetaData) return;

    TArray<FSaveMetaDataEntry>& MetaFiles = LoadedSaveMetaData->GetSaveFileMetaDataRef();
    MetaFiles.Sort([] (
            const FSaveMetaDataEntry& A,
            const FSaveMetaDataEntry& B)
            {
                return A.Timestamp > B.Timestamp;
            });

        // Purge old saves
        while (MetaFiles.Num() > MaxNumSaveFiles)
        {
            const FSaveMetaDataEntry& Oldest = MetaFiles.Last();

            DeleteSaveFile(Oldest.Filename);

            MetaFiles.RemoveAt(MetaFiles.Num() - 1);
        }
}

FString UDmtSaveSubsystem::GenerateSaveFilename()
{
    const int64 Time = FDateTime::UtcNow().ToUnixTimestamp();
    static int32 Counter = 0;

    return FString::Printf(TEXT("Save_%lld_%02d"), Time, Counter++);
}



int32 UDmtSaveSubsystem::GetCurrentUserIndex() const
{
#if PLATFORM_XBOXONE
	return IXboxLiveAPI::GetCurrentUserIndex();
#elif PLATFORM_PS4
	return IPS4API::GetCurrentUserIndex();
#else 
	return 0;
#endif

}
