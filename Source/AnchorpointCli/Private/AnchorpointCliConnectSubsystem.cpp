// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#include "AnchorpointCliConnectSubsystem.h"

#include <Async/Async.h>
#include <Dialogs/Dialogs.h>
#include <FileHelpers.h>
#include <Framework/Notifications/NotificationManager.h>
#include <ISourceControlModule.h>
#include <ISourceControlProvider.h>
#include <JsonObjectConverter.h>
#include <SourceControlHelpers.h>
#include <SourceControlOperations.h>
#include <UnsavedAssetsTrackerModule.h>
#include <Widgets/Notifications/SNotificationList.h>
#include <UObject/ObjectSaveContext.h>
#include <AssetRegistry/AssetRegistryModule.h>
#include <AssetRegistry/IAssetRegistry.h>

#include "AnchorpointCli.h"
#include "AnchorpointCliLog.h"
#include "AnchorpointCliOperations.h"
#include "AnchorpointCliProcess.h"

TOptional<FAnchorpointStatus> UAnchorpointCliConnectSubsystem::GetCachedStatus() const
{
	if (!bCanUseStatusCache)
	{
		return {};
	}

	FScopeLock ScopeLock(&StatusCacheLock);
	return StatusCache;
}

void UAnchorpointCliConnectSubsystem::UpdateStatusCacheIfPossible(const FAnchorpointStatus& Status)
{
	if (!bCanUseStatusCache)
	{
		return;
	}

	FScopeLock ScopeLock(&StatusCacheLock);
	StatusCache = Status;
}

void UAnchorpointCliConnectSubsystem::ClearStatusCache()
{
	FScopeLock ScopeLock(&StatusCacheLock);
	StatusCache.Reset();
}

bool UAnchorpointCliConnectSubsystem::IsCliConnected() const
{
	return Process && Process->IsRunning();
}

bool UAnchorpointCliConnectSubsystem::IsProjectConnected() const
{
	return IsCliConnected() && bCanUseStatusCache;
}

void UAnchorpointCliConnectSubsystem::RefreshConnection()
{
	TickConnection();
}

void UAnchorpointCliConnectSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	UPackage::PackageSavedWithContextEvent.AddUObject(this, &UAnchorpointCliConnectSubsystem::HandlePackageSaved);

	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	AssetRegistry.OnInMemoryAssetCreated().AddUObject(this, &UAnchorpointCliConnectSubsystem::HandleInMemoryAssetCreated);

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UAnchorpointCliConnectSubsystem::Tick), 30.0f);
}

void UAnchorpointCliConnectSubsystem::Deinitialize()
{
	Super::Deinitialize();
}

void UAnchorpointCliConnectSubsystem::TickConnection()
{
	FAnchorpointCliModule& CliModule = FAnchorpointCliModule::Get();
	const bool bUsesAnchorpoint = CliModule.IsCurrentProvider();
	if (!bUsesAnchorpoint)
	{
		if (Process)
		{
			UE_LOG(LogAnchorpointCli, Warning, TEXT("Disconnecting listener because the current provider is not Anchorpoint"));

			ToastConnectionState(false);

			Process->Cancel();
		}

		// We should not connect if the current provider is not Anchorpoint
		return;
	}

	TValueOrError<bool, FString> UserLoggedIn = AnchorpointCliOperations::IsLoggedIn();
	if (!UserLoggedIn.HasValue() || !UserLoggedIn.GetValue())
	{
		// We should not connect until we have a valid user
		return;
	}

	if (Process)
	{
		// Process already running and connection is established 
		return;
	}

	const bool bLaunchSuccess = LaunchProcess();
	if (!bLaunchSuccess)
	{
		UE_LOG(LogAnchorpointCli, Error, TEXT("Failed to launch process"));
		return;
	}

	Process->OnProcessUpdated.AddUObject(this, &UAnchorpointCliConnectSubsystem::OnProcessUpdated);
	Process->OnProcessEnded.AddUObject(this, &UAnchorpointCliConnectSubsystem::OnProcessEnded);

	UE_LOG(LogAnchorpointCli, Display, TEXT("Anchorpoint listener connected"));

	ToastConnectionState(true);
}

bool UAnchorpointCliConnectSubsystem::LaunchProcess()
{
	return false;
}

bool UAnchorpointCliConnectSubsystem::Tick(const float InDeltaTime)
{
	TickConnection();

	return true;
}

void UAnchorpointCliConnectSubsystem::RefreshStatus(bool bForce, TArray<FString> TargetFiles)
{
	TSharedRef<FUpdateStatus> UpdateRequest = ISourceControlOperation::Create<FUpdateStatus>();
	UpdateRequest->SetForceUpdate(bForce);

	AsyncTask(ENamedThreads::GameThread,
	          [this, UpdateRequest, TargetFiles]()
	          {
		          UE_LOG(LogAnchorpointCli, Display, TEXT("Update Status requested by Cli Connect"));
		          ISourceControlModule::Get().GetProvider().Execute(UpdateRequest, TargetFiles, EConcurrency::Asynchronous);
	          });
}

void UAnchorpointCliConnectSubsystem::OnProcessUpdated()
{
}

void UAnchorpointCliConnectSubsystem::OnProcessEnded()
{
	UE_LOG(LogAnchorpointCli, Verbose, TEXT("Listener canceled"));

	ToastConnectionState(false);

	if (Process)
	{
		Process.Reset();
	}
}

void UAnchorpointCliConnectSubsystem::ToastConnectionState(bool bConnected)
{
	const FText ConnectText = NSLOCTEXT("Anchorpoint", "AnchorpointCliConnected", "Anchorpoint Unreal Engine Integration activated");
	const FText DisconnectText = NSLOCTEXT("Anchorpoint", "AnchorpointCliDisconnected", "Anchorpoint Unreal Engine Integration deactivated");

	const FSlateBrush* ConnectBrush = FAppStyle::Get().GetBrush("Icons.SuccessWithColor.Large");
	const FSlateBrush* DisconnectBrush = FAppStyle::Get().GetBrush("Icons.ErrorWithColor.Large");

	FNotificationInfo* Info = new FNotificationInfo(bConnected ? ConnectText : DisconnectText);
	Info->ExpireDuration = 2.0f;
	Info->Image = bConnected ? ConnectBrush : DisconnectBrush;

	FSlateNotificationManager::Get().QueueNotification(Info);
}

void UAnchorpointCliConnectSubsystem::HandlePackageSaved(const FString& InPackageFilename, UPackage* InPackage, FObjectPostSaveContext InObjectSaveContext)
{
	if (TryPatchStatus(OnAssetSavedPatchStatus, InPackageFilename))
	{
		UE_LOG(LogAnchorpointCli, Verbose, TEXT("CachedStatus was patched for Saved Package: %s"), *InPackageFilename);
		RefreshStatus(false, {});

		return;
	}

	// Whatever state we had is officially no longer valid.
	ClearStatusCache();

	// This will automatically clear and re-add if it's already on-going
	FTimerDelegate RefreshDelegate = FTimerDelegate::CreateWeakLambda(this, [this]()
	{
		RefreshStatus(bCanUseStatusCache, {});
	});
	GEditor->GetTimerManager()->SetTimer(RefreshTimerHandle, RefreshDelegate, RefreshDelay, false);
}

void UAnchorpointCliConnectSubsystem::HandleInMemoryAssetCreated(UObject* InAsset)
{
	if (TryPatchStatus(OnInMemoryAssetCreatedPatchStatus, InAsset))
	{
		UE_LOG(LogAnchorpointCli, Verbose, TEXT("CachedStatus was patched for in-memory asset: %s"), *InAsset->GetPathName());
		RefreshStatus(false, {});
	}
}
