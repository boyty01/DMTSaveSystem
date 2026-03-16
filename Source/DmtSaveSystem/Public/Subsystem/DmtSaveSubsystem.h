// Copyirght DMTesseract. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "GameFramework/SaveGame.h"
#include "SaveTypes.h"
#include "DmtSaveSubsystem.generated.h"





/**
 * Global Save/Load State management with Mutli-thread support.  For the most part, logic runs entirely on the game thread, aside from writing to disk which is delegated to 
 * a background thread with copies of the cache data. All cache modifications are done under FScopeLock (mutex) for safety and foundational support for any multi-threading changes in the future. 
 * (Although given most save data is done on UPROPERTY's this is unlikely to happen)
 * 
 * Actors that should have their data saved should implement UDmtSaveInterface and handle packing / unpacking their data via the Serialize / Deserialize interface functions. 
 * The Subsystem takes no responsibility for HOW an actor is packed, aside from the data being packed in an FInstancedStruct and wrapped in FSaveActorDataChain. See FSaveActorDataChain in SaveTypes.h

 * Additionally, for blueprint compatibility, Serialize and Deserialize pass a UObject class that wraps the FSaveActorDataChain for hierarchical support in blueprints. Since Blueprints can't pass a ref of
 * a struct as an input param, the UDmtSaveDataPacket class is passed instead, allowing Super() calls at blueprint level to offload the Serialize and Deserialize logic to the appropriate class. 
 * 
 * When Serializing, use Packet->AddPacket(FString Name, FInstancedStruct) to store the custom data. Use the Same Name to retrieve it with Packet->GetPacket(const FString Name, FInstancedStruct& Data)
 * 
 * 
 * SaveCheckpoint(const FString MapName) Is the entry point for saving the state, and handles snapshotting all live actors before packing the cache into an archive for IO.
 * 
 * Use InitialiseNewGame() to create a new save file. New saves will not be saved to disk until SaveCheckpoint() is called. 
 * 
 * GetMetaDataSave() will grab the meta data save file for UI to parse the List of save data.
 * Use LoadGameSlot() to load the data from the slot by name.
 */

DECLARE_LOG_CATEGORY_EXTERN(LogSaveSubsystem, Log, Log);

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnSaveStarted);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnSaveComplete, const bool, bSuccessful);

UCLASS()
class DMTSAVESYSTEM_API UDmtSaveSubsystem final : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/* Transition point between worlds, After previous worlds are cleaned up but before the new world is available. Loads the save data in advance of the level being loaded. */
	void OnPreLoadMap(const FString& MapName);

	/*Earliest point we can safely grab a reference to a new world. */
	void OnPostLoadMap(UWorld* World, const UWorld::InitializationValues IValues);

	// Delegate when world is cleaning up, so we can clean up our references / delegates.
	void HandleWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources);

	UPROPERTY(BlueprintAssignable) 
	FOnSaveStarted OnSaveStarted;

	UPROPERTY(BlueprintAssignable) 
	FOnSaveComplete OnSaveComplete;

	// Start a new game save. Creates a new save file and loads it into memory. Does not write to disk at this point for project-level control. Save files bNewGame is flagged as true.
	UFUNCTION(BlueprintCallable, Category = "SaveSubsystem") 
	bool InitialiseNewGame(USaveGame*& NewSave);

	UFUNCTION(BlueprintCallable, Category = "SaveSubsystem")
	bool SaveCheckpoint(const FString CheckpointName);

	// Load a save game by the given slot name. passes back the Last Map and Checkpoint names from the loaded save file.
	UFUNCTION(BlueprintCallable, Category = "SaveSubsystem")
	bool LoadGameSlot(const FString SlotName, FString& _LastMapName, FString& _LastCheckpointName);

	UFUNCTION(BlueprintCallable, Category = "SaveSubsystem")
	UDmtSaveMetaData* GetMetaDataSave();

	// Update save meta data file 
	UFUNCTION(BlueprintCallable, Category = "SaveSubsystem")
	void UpdateGameProgressMetaData(const FInstancedStruct Data, const bool bWriteToDisk = true);

	UFUNCTION()
	void CreateSaveMetaData(const FString SlotName);

	UFUNCTION(BlueprintCallable)
	bool DeleteSaveFile(const FString& Filename);

	//Check whether any save file is currently loaded.
	UFUNCTION(BlueprintCallable, BlueprintPure)
	bool IsSaveFileLoaded() {
		return IsValid(LoadedSaveFile);
	};

private:

	FString ActiveMapName;
	UWorld* ActiveWorld;
	FString LastCheckpointName;

	// delegate handles for world actor events
	FDelegateHandle AddActorDelegateHandle;
	FDelegateHandle RemoveActorDelegateHandle;

	/* calls Serialize() on the target actor, passing an empty UDmtSaveGamePacket for the actor to pack its save data appropriately. 
	This handles distinguishing which cache an actor is placed in, with support for migrating actors that are placed in a level into spawned runtime actors if they
	wander outside of their home WP cell. Once an actor leaves their cell, they are permanently migrated, even if they walk move back into their home cell. Migrated actors
	have their local level data "tombstoned" which flags them to be destroyed immediately, replacing them with the dynamic version.
	*/
	void CacheActor(AActor* Actor);

	// Calls Deserialize() on the target actor, passing the populated UDmtSaveGamePacket that it can pull from.
	void TryRestoreActor(AActor* Actor);

	// delegate callback for when a new cell is loaded.
	void OnLevelAdded(ULevel* InLevel, UWorld* InWorld);
	
	// checks if a spatially loaded actor has migrated too far from it's origin position to be handled by world partition streaming logic. 
	// Migrated actors are Level Placed actors that need to be managed as Runtime Spawned Actors instead.
	bool HasActorMigrated(AActor* Actor);

	void HandleActorSpawned(AActor* Actor);

	void HandleActorRemoved(AActor* Actor);

	void ReifyDynamicActorsInArea(FVector ViewLocation, float Radius);

	FGuid GetOrGenerateStableActorID(AActor* Actor);

	// reusable wrapper for FSaveActorDataChain that blueprints can properly pass around during serialize/deserialize function calls.
	UPROPERTY()
	UDmtSaveDataPacket* SharedPacket = nullptr;

	int32 MaxNumSaveFiles{ 10 };

	UPROPERTY() 
	FString MetaDataSaveFileName{ "DmtSaveGameMeta" };

	// the cache for the currently active level's save data.
	UPROPERTY() 
	TMap<FGuid, FSaveActorDataChain> LocalSaveCache;

	// cache for actors that were spawned at runtime and are not stored in runtime cells (but are spatially loaded).
	UPROPERTY()
	TMap<FGuid, FSaveActorDataChain> SpawnedActorCache;

	// the cache for persistent actors, like the player.
	UPROPERTY() 
	TMap<FName, FSaveActorDataChain> GlobalSaveCache;

	UPROPERTY() 
	UDmtSaveGame* LoadedSaveFile;

	// in-memory copy of save metadata
	UPROPERTY() 
	UDmtSaveMetaData* LoadedSaveMetaData;

	mutable FCriticalSection SaveCacheMutex;

	mutable FCriticalSection SaveFileMutex;

	mutable FCriticalSection SaveMetaDataMutex;

	// iterates all live actors in the current level and cache their data, in prep for save.
	void UpdateCacheFromLiveActors();

	// async version of UpdateCacheFromLiveActors, limits the number of actors that can cache per frame, to avoid hitches. 
	void UpdateCacheFromLiveActorsAsync(TFunction<void()> OnComplete);

	FSaveCacheSnapshot CopyCaches();

	bool SaveSnapshotToDisk(FSaveCacheSnapshot& Snapshot);

	bool SaveMetaData();

	void ManageMetaData();

	FString GenerateSaveFilename();

	void CreateSaveMetaData_Internal(const FString& SlotName);

	// platform specific logic for getting the user index for save games.
	int32 GetCurrentUserIndex() const;
};
