// Copyirght DMTesseract. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "DmtPersistentActor.generated.h"



// This class does not need to be modified.
UINTERFACE(MinimalAPI)
class UDmtPersistentActor : public UInterface
{
	GENERATED_BODY()
};

/**
 *
 */
class DMTSAVESYSTEM_API IDmtPersistentActor
{
	GENERATED_BODY()

	// Add interface functions to this class. This is the class that will be inherited to implement this interface.

public:

	// Get a persistent name for this actor. Used to save against global actors instead of per-level. Only used if IsPersistentActor is true.
	UFUNCTION(BlueprintCallable, BlueprintNativeEvent, Category = "SaveGame")
	FName GetPersistentName();

};