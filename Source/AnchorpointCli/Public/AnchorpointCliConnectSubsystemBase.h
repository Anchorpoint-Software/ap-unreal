// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#pragma once

#include <EditorSubsystem.h>

#include "AnchorpointCliStatus.h"

#include "AnchorpointCliConnectSubsystemBase.generated.h"

class FAnchorpointCliProcess;

/**
 * Kind of change reported for a set of files by the live connection
 */
enum class EAnchorpointFilesChange : uint8
{
	Invalid,
	Locked,
	Unlocked,
	Outdated,
	Updated
};

/**
 * Subsystem responsible for handling the live connection to the Anchorpoint CLI
 */
UCLASS(Abstract)
class ANCHORPOINTCLI_API UAnchorpointCliConnectSubsystemBase : public UEditorSubsystem
{
	GENERATED_BODY()

public:
	/**
	 * Returns the current cached version of the status if caching is enabled
	 */
	TOptional<FAnchorpointStatus> GetCachedStatus() const;
	/**
	 * Updates the cached version of the status with a newer value if caching is enabled
	 */
	void UpdateStatusCacheIfPossible(const FAnchorpointStatus& Status);
	/**
	 * Discards the cached status so the next query fetches fresh data
	 */
	void ClearStatusCache();
	/**
	 * Delegate executed when an asset is saved allowing implementer to patch the cached status instead of refreshing it
	 */
	using FOnAssetSavedPatchStatus = TDelegate<bool(FAnchorpointStatus& InOutStatus, const FString& InPackageFilename)>;
	FOnAssetSavedPatchStatus OnAssetSavedPatchStatus;
	/**
	 * Delegate executed when an asset is created in memory allowing implementer to patch the cached status instead of refreshing it
	 */
	using FOnInMemoryAssetCreatedPatchStatus = TDelegate<bool(FAnchorpointStatus& InOutStatus, UObject* InAsset)>;
	FOnInMemoryAssetCreatedPatchStatus OnInMemoryAssetCreatedPatchStatus;
	/**
	 * Callback executed after a message is received and parsed, but before it is handled
	 */
	TMulticastDelegate<void(EAnchorpointFilesChange InType, const TArray<FString>& InFiles)> OnPreMessageHandled;
	/**
	 * Delegate executed when a message is received allowing implementer to patch the cached status instead of refreshing it
	 */
	using FOnMessageReceivedPatchStatus = TDelegate<bool(FAnchorpointStatus& InOutStatus, EAnchorpointFilesChange InType, const TArray<FString>& InFiles)>;
	FOnMessageReceivedPatchStatus OnMessageReceivedPatchStatus;
	/**
	 * Checks if the integration is currently connected to the Anchorpoint CLI
	 */
	bool IsCliConnected() const;
	/**
	 * Checks if the integration has the project currently connected to the Anchorpoint CLI
	 */
	bool IsProjectConnected() const; 
	/**
	 * Called externally when something relevant happened to refresh the connection immediately
	 */
	void RefreshConnection();
	/**
	 * Splits the output of the CLI process into complete JSON objects, the incomplete remainder is returned via OutRemainder
	 */
	static TArray<FString> SplitJsonObjects(const FString& InOutput, FString& OutRemainder);

protected:
	//~ Begin UEditorSubsystem Interface
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	//~ End UEditorSubsystem Interface

	/**
	 * Called at fixed intervals to check the status of the connection
	 */
	bool Tick(const float InDeltaTime);
	/**
	 * Checks if the connection to the Anchorpoint CLI is established and if not, starts the connection
	 */
	void TickConnection();
	/**
	 * Refreshes the Source Control status of the files in the message 
	 */
	void RefreshStatus(bool bForce, TArray<FString> TargetFiles);
	/**
	 * Creates the Process running the CLI live connection and launches it
	 */
	virtual bool LaunchProcess();

	/**
	 * Callback executed when the CLI process is updated 
	 */
	virtual void OnProcessUpdated();
	/**
	 * Callback executed when the CLI process finishes 
	 */
	void OnProcessEnded();
	/**
	 * Displays a toast message indicating the connection state
	 */
	void ToastConnectionState(bool bConnected);
	/**
	 * Callback executed when a package (asset or actor) is saved to disk
	 */
	void HandlePackageSaved(const FString& InPackageFilename, UPackage* InPackage, FObjectPostSaveContext InObjectSaveContext);
	/**
	 * Callback executed when an asset is created in memory (e.g. via duplication) before it is ever saved to disk
	 */
	void HandleInMemoryAssetCreated(UObject* InAsset);
	/**
	 * Safely runs delegates which need to modify the cached status or early outs if not possible
	 */
	template <typename... DelegateArgs, typename... CallArgs>
	bool TryPatchStatus(const TDelegate<bool(FAnchorpointStatus&, DelegateArgs...)>& Delegate, CallArgs&&... FuncArgs)
	{
		if (!Delegate.IsBound() || !StatusCache)
		{
			return false;
		}

		FScopeLock ScopeLock(&StatusCacheLock);
		return Delegate.Execute(*StatusCache, Forward<CallArgs>(FuncArgs)...);
	}

	/**
	 * The process that is running the Anchorpoint CLI connect command
	 */
	TSharedPtr<FAnchorpointCliProcess> Process = nullptr;
	/**
	 * Indicates if the project is connected, and we should use the status cache to avoid unnecessary status checks
	 */
	bool bCanUseStatusCache = false;
	/**
	 * Result of the last "status" command. This should contain all the files in the project not just the ones in the message
	 */
	TOptional<FAnchorpointStatus> StatusCache;
	/*
	 * Mutex used to ensure the status cache is not accessed or modified concurrently.
	 */
	mutable FCriticalSection StatusCacheLock;
	/**
	 * Handle for the deferred status refresh scheduled after package saves
	 */
	FTimerHandle RefreshTimerHandle;
	/**
	 * Delay (in seconds) before the deferred status refresh fires
	 */
	float RefreshDelay = 1.0f;
};

