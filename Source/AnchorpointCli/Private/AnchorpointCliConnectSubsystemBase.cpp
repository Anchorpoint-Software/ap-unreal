// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#include "AnchorpointCliConnectSubsystemBase.h"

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

TOptional<FAnchorpointStatus> UAnchorpointCliConnectSubsystemBase::GetCachedStatus() const
{
	if (!bCanUseStatusCache)
	{
		return {};
	}

	FScopeLock ScopeLock(&StatusCacheLock);
	return StatusCache;
}

void UAnchorpointCliConnectSubsystemBase::UpdateStatusCacheIfPossible(const FAnchorpointStatus& Status)
{
	if (!bCanUseStatusCache)
	{
		return;
	}

	FScopeLock ScopeLock(&StatusCacheLock);
	StatusCache = Status;
}

void UAnchorpointCliConnectSubsystemBase::ClearStatusCache()
{
	FScopeLock ScopeLock(&StatusCacheLock);
	StatusCache.Reset();
}

bool UAnchorpointCliConnectSubsystemBase::IsCliConnected() const
{
	return Process && Process->IsRunning();
}

bool UAnchorpointCliConnectSubsystemBase::IsProjectConnected() const
{
	return IsCliConnected() && bCanUseStatusCache;
}

void UAnchorpointCliConnectSubsystemBase::RefreshConnection()
{
	TickConnection();
}

TArray<FString> UAnchorpointCliConnectSubsystemBase::SplitJsonObjects(const FString& InOutput, FString& OutRemainder)
{
	// Note: The process joins its output chunks with line terminators, they can be removed because JSON never contains raw newlines
	FString Output = InOutput;
	Output.ReplaceInline(TEXT("\t"), TEXT(""));
	Output.ReplaceInline(TEXT("\r"), TEXT(""));
	Output.ReplaceInline(TEXT("\n"), TEXT(""));

	TArray<FString> Objects;
	int32 ObjectStart = INDEX_NONE;
	int32 Depth = 0;
	bool bInString = false;
	bool bEscaped = false;

	for (int32 Index = 0; Index < Output.Len(); Index++)
	{
		const TCHAR Char = Output[Index];

		if (bInString)
		{
			if (bEscaped)
			{
				bEscaped = false;
			}
			else if (Char == TEXT('\\'))
			{
				bEscaped = true;
			}
			else if (Char == TEXT('"'))
			{
				bInString = false;
			}
			continue;
		}

		if (Char == TEXT('"'))
		{
			bInString = true;
		}
		else if (Char == TEXT('{'))
		{
			if (Depth == 0)
			{
				ObjectStart = Index;
			}
			Depth++;
		}
		else if (Char == TEXT('}') && Depth > 0)
		{
			Depth--;
			if (Depth == 0)
			{
				Objects.Add(Output.Mid(ObjectStart, Index - ObjectStart + 1));
				ObjectStart = INDEX_NONE;
			}
		}
	}

	OutRemainder = ObjectStart != INDEX_NONE ? Output.Mid(ObjectStart) : FString();
	return Objects;
}

void UAnchorpointCliConnectSubsystemBase::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	UPackage::PackageSavedWithContextEvent.AddUObject(this, &UAnchorpointCliConnectSubsystemBase::HandlePackageSaved);

	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	AssetRegistry.OnInMemoryAssetCreated().AddUObject(this, &UAnchorpointCliConnectSubsystemBase::HandleInMemoryAssetCreated);

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UAnchorpointCliConnectSubsystemBase::Tick), 30.0f);
}

void UAnchorpointCliConnectSubsystemBase::Deinitialize()
{
	Super::Deinitialize();
}

void UAnchorpointCliConnectSubsystemBase::TickConnection()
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

	Process->OnProcessUpdated.AddUObject(this, &UAnchorpointCliConnectSubsystemBase::OnProcessUpdated);
	Process->OnProcessEnded.AddUObject(this, &UAnchorpointCliConnectSubsystemBase::OnProcessEnded);

	UE_LOG(LogAnchorpointCli, Display, TEXT("Anchorpoint listener connected"));

	ToastConnectionState(true);
}

bool UAnchorpointCliConnectSubsystemBase::LaunchProcess()
{
	return false;
}

bool UAnchorpointCliConnectSubsystemBase::Tick(const float InDeltaTime)
{
	TickConnection();

	return true;
}

void UAnchorpointCliConnectSubsystemBase::RefreshStatus(bool bForce, TArray<FString> TargetFiles)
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

void UAnchorpointCliConnectSubsystemBase::OnProcessUpdated()
{
}

void UAnchorpointCliConnectSubsystemBase::OnProcessEnded()
{
	UE_LOG(LogAnchorpointCli, Verbose, TEXT("Listener canceled"));

	ToastConnectionState(false);

	if (Process)
	{
		Process.Reset();
	}
}

void UAnchorpointCliConnectSubsystemBase::ToastConnectionState(bool bConnected)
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

void UAnchorpointCliConnectSubsystemBase::HandlePackageSaved(const FString& InPackageFilename, UPackage* InPackage, FObjectPostSaveContext InObjectSaveContext)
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

void UAnchorpointCliConnectSubsystemBase::HandleInMemoryAssetCreated(UObject* InAsset)
{
	if (TryPatchStatus(OnInMemoryAssetCreatedPatchStatus, InAsset))
	{
		UE_LOG(LogAnchorpointCli, Verbose, TEXT("CachedStatus was patched for in-memory asset: %s"), *InAsset->GetPathName());
		RefreshStatus(false, {});
	}
}
