// Copyirght DMTesseract. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include <StructUtils/InstancedStruct.h>
#include "SaveTypes.h"
#include "DmtSaveInterface.generated.h"



// This class does not need to be modified.
UINTERFACE(MinimalAPI)
class UDmtSaveInterface : public UInterface
{
	GENERATED_BODY()
};

/**
 * 
 */
class DMTSAVESYSTEM_API IDmtSaveInterface
{
	GENERATED_BODY()

	// Add interface functions to this class. This is the class that will be inherited to implement this interface.

public:

	// Interface call to allow saveable actors to explicitly reject deserialization on their next load window.
	UFUNCTION(BlueprintCallable, BlueprintNativeEvent, Category = "SaveGame")
	ESaveActorRestoreState GetSaveRestoreState();

	// Serialize the actors save data into its custom struct and pass it back to the save system.
	UFUNCTION(BlueprintCallable, BlueprintNativeEvent, Category = "SaveGame")
	void SerializeActor(UDmtSaveDataPacket* Packet);

	// Deserialize the actors save data and update its runtime state with the data.
	UFUNCTION(BlueprintCallable, BlueprintNativeEvent, Category ="SaveGame")
	void DeserializeActor(UDmtSaveDataPacket* Packet);

	// On pushed to save cache. Called on the actor after serialization. 
	UFUNCTION(BlueprintNativeEvent, Category = "SaveGame")
	void OnActorPushedToCache();

	//on pulled from save cache. Called on the actor after deserialization.
	UFUNCTION(BlueprintNativeEvent, Category = "SaveGame")
	void OnActorPulledFromCache();

};
