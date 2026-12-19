// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#pragma once

#include "AnchorpointCliConnectSubsystemBase.h"

#include "AnchorpointCliConnectSubsystem.generated.h"

class ILevelEditor;

/**
 * Structure of the JSON messages received from the Anchorpoint CLI connect
 */
USTRUCT()
struct FAnchorpointConnectMessage
{
	GENERATED_BODY()

	UPROPERTY()
	FString Id;

	UPROPERTY()
	FString Type;

	UPROPERTY()
	TArray<FString> Files;

	static TOptional<TArray<FAnchorpointConnectMessage>> ParseStringToMessages(const FString& InString);
};

/**
 * Structure of the JSON messages sent to the Anchorpoint CLI connect
 */
USTRUCT()
struct FAnchorpointCliConnectResponse
{
	GENERATED_BODY()

	UPROPERTY()
	FString Id;

	UPROPERTY()
	FString Error;
};

/**
 * Subsystem handling the live connection to the Anchorpoint CLI via the connect command
 */
UCLASS()
class ANCHORPOINTCLI_API UAnchorpointCliConnectSubsystem : public UAnchorpointCliConnectSubsystemBase
{
	GENERATED_BODY()

public:
	/**
	 * Callback executed after a message is received and parsed, but before it is handled
	 */
	TMulticastDelegate<void(const FAnchorpointConnectMessage& InMessage)> OnPreMessageHandled;
	/**
	 * Delegate executed when a message is received allowing implementer to patch the cached status instead of refreshing it
	 */
	using FOnMessageReceivedPatchStatus = TDelegate<bool(FAnchorpointStatus& InOutStatus, const FAnchorpointConnectMessage& InMessage)>;
	FOnMessageReceivedPatchStatus OnMessageReceivedPatchStatus;

private:
	//~ Begin UEditorSubsystem Interface
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	//~ End UEditorSubsystem Interface

	//~ Begin UAnchorpointCliConnectSubsystemBase Interface
	virtual bool LaunchProcess() override;
	virtual void OnProcessUpdated() override;
	//~ End UAnchorpointCliConnectSubsystemBase Interface

	/**
	 * Checks if the project has been saved and if not, returns an error message
	 */
	TOptional<FString> CheckProjectSaveStatus(const TArray<FString>& Files);
	/**
	 * Stats the sync process by unlinking the files in the message
	 */
	void StartSync(const FAnchorpointConnectMessage& Message);
	/**
	 * Unlinks and relinks the packages in order to allow Anchorpoint to perform the pull externally
	 */
	void PerformSync(const FAnchorpointConnectMessage& Message);
	/**
	 * Completes the sync process by reloading the files in the message
	 */
	void StopSync(const FAnchorpointConnectMessage& Message);
	/**
	 * Callback executed when a message is received from the Anchorpoint CLI
	 */
	void HandleMessage(const FAnchorpointConnectMessage& Message);
	/**
	 * Function used to reply to a certain message based their Id via stdin. Optionally send an error message.
	 */
	void RespondToMessage(const FString& Id, TOptional<FString> Error = TOptional<FString>());
	/**
	 * Callback executed to determine if the sync operation is completed
	 */
	bool UpdateSync(const TArray<FString>& PackageFilenames);
	/**
	 * Callback executed to handle the fake Anchorpoint CLI messages sent via console commands
	 */
	void OnFakeAnchorpointCliMessage(const TArray<FString>& Params, UWorld* InWorld, FOutputDevice& Ar);
	/**
	 * Callback executed when the level editor creation is finished
	 */
	void OnLevelEditorCreated(TSharedPtr<ILevelEditor> LevelEditor);
	/**
	 * Callback executed to determine what icon should be shown next to the revision control status bar
	 */
	const FSlateBrush* GetDrawerIcon() const;
	/**
	 * Callback executed to determine what tooltip text should be shown for the icon next to the revision control status bar 
	 */
	FText GetDrawerText() const;

	/**
	 * Sanity check to ensure that the sync operation is not started multiple times
	 */
	bool bSyncInProgress = false;
	/**
	 * Command line console object used to handle the fake Anchorpoint CLI messages
	 */
	IConsoleObject* FakeAnchorpointCliMessage = nullptr;
};
