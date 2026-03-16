// Copyirght DMTesseract. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include <StructUtils/InstancedStruct.h>
#include "GameFramework/SaveGame.h"
#include "Kismet/GameplayStatics.h"
#include "SaveTypes.generated.h"


// restore states for actors loaded in the level. Signals the subsystem how the actor should be handled when it's loaded.
UENUM(BlueprintType)
enum class ESaveActorRestoreState : uint8
{
	RESTORE, // deserialize the data on disk. 
	DEFAULT, // do not deserialize, but leave the actor alive, in its default state.
	DESTROY // destroy the actor explicitly. This will still trigger serialization as part of the life cycle.
};

USTRUCT(BlueprintType)
struct FSaveActorDataChain
{

	GENERATED_BODY()

	UPROPERTY()
	TSoftClassPtr<AActor> ActorClass;

	UPROPERTY()
	FTransform ActorTransform;

	UPROPERTY()
	ESaveActorRestoreState RestoreState{ ESaveActorRestoreState::RESTORE };

	UPROPERTY()
	bool bIsSpatiallyLoaded;

	// only relevant to dynamic level actors to track their current spawn state.
	UPROPERTY()
	bool bIsCurrentlySpawned{ false };

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	TMap<FString, FInstancedStruct> DataLayers;
};

UCLASS()
class DMTSAVESYSTEM_API UDmtSaveDataPacket : public UObject
{
	GENERATED_BODY()

public:

	UFUNCTION(BlueprintCallable)
	void AddPacket(FString Name, FInstancedStruct Data)
	{
		DataChain.DataLayers.Emplace(Name, Data);
	}

	UFUNCTION(BlueprintCallable)
	bool GetPacket(const FString Name, FInstancedStruct& Data)
	{
		if (FInstancedStruct* Struct = DataChain.DataLayers.Find(Name))
		{
			Data = *Struct;
			return true;
		}
		return false;
	}

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	FSaveActorDataChain DataChain;


};



USTRUCT()
struct FSaveLevelData
{
	GENERATED_BODY()

	// data from actors that exist in the level data
	UPROPERTY()
	TMap<FGuid, FSaveActorDataChain> LevelActorData;

	// data from actors spawned at runtime. These need to be managed and restored manually.
	UPROPERTY()
	TMap<FGuid, FSaveActorDataChain> SpawnedActors;
};


USTRUCT()
struct FSaveCacheSnapshot
{
	GENERATED_BODY()

	// Copy of per-map actors
	TMap<FGuid, FSaveActorDataChain> Local;

	// Copy of persistent/global actors
	TMap<FName, FSaveActorDataChain> Global;

	TMap<FGuid, FSaveActorDataChain> LocalSpawned;
};


USTRUCT()
struct FSaveThumbnail
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Width;

	UPROPERTY()
	int32 Height;

	UPROPERTY()
	TArray<FColor> Pixels;
};


USTRUCT(BlueprintType)
struct FSaveMetaDataEntry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	FDateTime  Timestamp;

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	FString Filename;

	UPROPERTY()
	FSaveThumbnail Thumbnail;

	bool operator== (const FSaveMetaDataEntry& Other) const
	{
		return Filename == Other.Filename;
	} ;
};

/**
* Actual progressive save game file. This is a snapshot of a current playthrough, with all saved level data stored in LevelData, and all persistent data 
* stored in GlobalData. Persistent data cannot rely on FGuid for identity, so their identity must be explicitly decided per-project. for example, Player data should be given
* the key "Player", so that deserializer knows what data to request.
**/
UCLASS()
class DMTSAVESYSTEM_API UDmtSaveGame : public USaveGame
{
	GENERATED_BODY()

public:

	UPROPERTY()
	bool bIsNewGame{ true };

	UPROPERTY()
	FString LastMapName;

	UPROPERTY()
	FString LastCheckpointName;

	UPROPERTY()
	TMap<FName, FSaveActorDataChain> GlobalData;

	UPROPERTY()
	TMap<FString, FSaveLevelData> LevelData;

};



/*
* Project agnostic meta data storage. 
* Stores an InstancedStruct object that projects can cast to their appropriate type where necessary, for persistent game progress tracked outside of live save files.
* Also stores meta data for save files for pruning and management.
*/
UCLASS()
class DMTSAVESYSTEM_API UDmtSaveMetaData : public USaveGame
{
	GENERATED_BODY()

public:

	UFUNCTION(BlueprintCallable)
	FInstancedStruct GetMetaData() { return GameProgress; };
	
	UFUNCTION(BlueprintCallable)
	void SetMetaData(FInstancedStruct Data) { GameProgress = Data; };

	UFUNCTION(BlueprintCallable)
	void NewSaveFile(const FSaveMetaDataEntry NewEntry)
	{
		SaveFiles.Add(NewEntry);
	}

	UFUNCTION(BlueprintCallable)
	TArray<FSaveMetaDataEntry> GetSaveFileMetaData() { return SaveFiles; };

	// optimised version of GetSavedFileMetaData for native code. Passes a ref instead of a copy.
	TArray<FSaveMetaDataEntry>& GetSaveFileMetaDataRef() { return SaveFiles; };
	UFUNCTION()
	void DeleteMetaData(const FString FileName)
	{
		SaveFiles.RemoveAll(
			[FileName](const FSaveMetaDataEntry& Entry)
			{
				return Entry.Filename == FileName;
			}
		);
	}

private:

	

	UPROPERTY()
	FInstancedStruct GameProgress;

	UPROPERTY()
	TArray<FSaveMetaDataEntry> SaveFiles;
};