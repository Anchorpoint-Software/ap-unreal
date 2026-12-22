// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#pragma once

#include "AnchorpointCliConnectSubsystemBase.h"

#include "AnchorpointCliConnectSubsystemV2.generated.h"

class FJsonObject;

/**
 * Subsystem handling the live connection to the Anchorpoint CLI V2 via the watch command
 */
UCLASS()
class ANCHORPOINTCLI_API UAnchorpointCliConnectSubsystemV2 : public UAnchorpointCliConnectSubsystemBase
{
	GENERATED_BODY()

private:
	//~ Begin UEditorSubsystem Interface
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	//~ End UEditorSubsystem Interface

	//~ Begin UAnchorpointCliConnectSubsystemBase Interface
	virtual bool LaunchProcess() override;
	virtual void OnProcessUpdated() override;
	//~ End UAnchorpointCliConnectSubsystemBase Interface

	/**
	 * Callback executed when an event is received from the Anchorpoint CLI watch
	 */
	void HandleEvent(const TSharedPtr<FJsonObject>& InEvent);
};
