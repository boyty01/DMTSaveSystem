// Copyirght DMTesseract. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "DmtDynamicLevelActor.generated.h"



// This class does not need to be modified.
UINTERFACE(MinimalAPI)
class UDmtDynamicLevelActor : public UInterface
{
	GENERATED_BODY()
};

/**
 *
 */
class DMTSAVESYSTEM_API IDmtDynamicLevelActor
{
	GENERATED_BODY()

	// Add interface functions to this class. This is the class that will be inherited to implement this interface.

public:

	// Get the FGuid associated with this actor. 
	UFUNCTION(BlueprintCallable, BlueprintNativeEvent, Category = "SaveGame")
	FGuid GetActorSaveId();

	// Inject an FGuid. Typically don't call this manually. This is injected by the SaveSubsystem when needed. This should set the FGuid variable that is returned by GetActorSaveId()
	UFUNCTION(BlueprintCallable, BlueprintNativeEvent, Category = "SaveGame")
	void SetActorSaveId(FGuid NewId);

	UFUNCTION(BlueprintCallable, BlueprintNativeEvent, Category = "SaveGame")
	bool GetWasSpawnedAtRuntime();

	UFUNCTION(BlueprintCallable, BlueprintNativeEvent, Category = "SaveGame")
	bool SetWasSpawnedAtRuntime();
};