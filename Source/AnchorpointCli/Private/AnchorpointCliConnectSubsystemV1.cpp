// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#include "AnchorpointCliConnectSubsystemV1.h"

#include <Async/Async.h>
#include <Dialogs/Dialogs.h>
#include <FileHelpers.h>
#include <JsonObjectConverter.h>
#include <LevelEditor.h>
#include <SourceControlHelpers.h>
#include <SourceControlOperations.h>
#include <UnsavedAssetsTrackerModule.h>

#include "AnchorpointCli.h"
#include "AnchorpointCliLog.h"
#include "AnchorpointCliOperations.h"
#include "AnchorpointCliProcess.h"

TArray<FString> ParseMessagesIntoArray(const FString& InString)
{
	TArray<FString> Messages;

	FString RemainingString = InString;

	while (!RemainingString.IsEmpty())
	{
		int32 BracketStart = INDEX_NONE;
		const bool bValidStart = RemainingString.FindChar(TEXT('{'), BracketStart);
		int32 BracketEnd = INDEX_NONE;
		const bool bValidEnd = RemainingString.FindChar(TEXT('}'), BracketEnd);

		if (bValidStart && bValidEnd)
		{
			const int32 BracketLen = BracketEnd - BracketStart + 1;

			FString Message = RemainingString.Mid(BracketStart, BracketLen);
			Message.ReplaceInline(TEXT("\t"), TEXT(""));
			Message.ReplaceInline(TEXT("\r"), TEXT(""));
			Message.ReplaceInline(TEXT("\n"), TEXT(""));

			Messages.Add(Message);
			RemainingString.RemoveAt(BracketStart, BracketLen);
			RemainingString.TrimStartAndEndInline();
		}
		else
		{
			// The remaining string has no valid structure, so we just add whatever is left as a message
			// so JSON parsing can handle the failure later.
			Messages.Add(RemainingString);
			RemainingString.Empty();
		}
	}

	return Messages;
}

TOptional<TArray<FAnchorpointConnectMessage>> FAnchorpointConnectMessage::ParseStringToMessages(const FString& InString)
{
	TArray<FAnchorpointConnectMessage> Messages;
	TArray<FString> StringMessages = ParseMessagesIntoArray(InString);
	for (const FString& StringMessage : StringMessages)
	{
		FScopedCategoryAndVerbosityOverride LogOverride(TEXT("LogJson"), ELogVerbosity::Error);

		FAnchorpointConnectMessage Message;
		if (FJsonObjectConverter::JsonObjectStringToUStruct(StringMessage, &Message))
		{
			// Anchorpoint CLI sends relative paths, so we need to convert them to full paths
			for (FString& File : Message.Files)
			{
				File = AnchorpointCliOperations::ConvertApInternalToFull(File);
			}

			Messages.Add(Message);
		}
		else
		{
			// NOTE: If any of the messages fails to parse, we abort the whole operation.
			// This is done to prevent deletion of the output data when it contains invalid data.
			return {};
		}
	}

	return Messages;
}

bool UAnchorpointCliConnectSubsystemV1::ShouldCreateSubsystem(UObject* Outer) const
{
	return !FAnchorpointCliModule::Get().IsCliV2();
}

void UAnchorpointCliConnectSubsystemV1::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	FakeAnchorpointCliMessage = IConsoleManager::Get().RegisterConsoleCommand(
		TEXT("FakeAnchorpointCliMessage"),
		TEXT("Mimics a message from the Anchorpoint CLI"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateUObject(this, &UAnchorpointCliConnectSubsystemV1::OnFakeAnchorpointCliMessage),
		ECVF_Default
	);

	FLevelEditorModule& LevelEditorModule = FModuleManager::LoadModuleChecked<FLevelEditorModule>("LevelEditor");
	LevelEditorModule.OnLevelEditorCreated().AddUObject(this, &UAnchorpointCliConnectSubsystemV1::OnLevelEditorCreated);
}

void UAnchorpointCliConnectSubsystemV1::Deinitialize()
{
	Super::Deinitialize();

	if (FakeAnchorpointCliMessage)
	{
		IConsoleManager::Get().UnregisterConsoleObject(FakeAnchorpointCliMessage);
	}
}

bool UAnchorpointCliConnectSubsystemV1::LaunchProcess()
{
	const FString CommandLineExecutable = FAnchorpointCliModule::Get().GetCliPath();

	TArray<FString> Args;
	Args.Add(FString::Printf(TEXT("--cwd=\"%s\""), *FPaths::ConvertRelativePathToFull(FPaths::ProjectDir())));
	Args.Add(TEXT("connect"));
	Args.Add(TEXT("--name \"Unreal\""));
	Args.Add(TEXT("--projectSaved"));
	Args.Add(TEXT("--changedFiles"));
	const FString CommandLineArgs = FString::Join(Args, TEXT(" "));

	Process = MakeShared<FAnchorpointCliProcess>();
	return Process->Launch(CommandLineExecutable, CommandLineArgs);
}

TOptional<FString> UAnchorpointCliConnectSubsystemV1::CheckProjectSaveStatus(const TArray<FString>& Files)
{
	FString ErrorMessage;

	FUnsavedAssetsTrackerModule& UnsavedTracker = FUnsavedAssetsTrackerModule::Get();
	for (const FString& UnsavedAsset : UnsavedTracker.GetUnsavedAssets())
	{
		if (Files.IsEmpty() || Files.Contains(UnsavedAsset))
		{
			ErrorMessage.Appendf(TEXT("%s is unsaved\n"), *AnchorpointCliOperations::ConvertFullPathToApInternal(UnsavedAsset));
		}
	}

	return !ErrorMessage.IsEmpty() ? ErrorMessage : TOptional<FString>();
}

void UAnchorpointCliConnectSubsystemV1::StartSync(const FAnchorpointConnectMessage& Message)
{
	if (bSyncInProgress)
	{
		RespondToMessage(Message.Id, FString(TEXT("Sync already in progress")));
		return;
	}

	bSyncInProgress = true;

	AsyncTask(ENamedThreads::GameThread,
	          [this, Message]()
	          {
		          PerformSync(Message);
	          });
}

void UAnchorpointCliConnectSubsystemV1::PerformSync(const FAnchorpointConnectMessage& Message)
{
	check(IsInGameThread());

	TArray<FString> PackageToReload;
	for (const FString& File : Message.Files)
	{
		FString PackageName;
		if (FPackageName::TryConvertFilenameToLongPackageName(File, PackageName, nullptr))
		{
			PackageToReload.Add(PackageName);
		}
	}

	FAssetData CurrentWorldAsset;
	for (const FString& PackageName : PackageToReload)
	{
		UPackage* Package = FindPackage(nullptr, *PackageName);
		if (UObject* Asset = Package ? Package->FindAssetInPackage() : nullptr)
		{
			if (Asset->IsPackageExternal())
			{
				if (Asset->GetWorld() && Asset->GetWorld() == GWorld && Asset->GetWorld()->GetPackage())
				{
					UE_LOG(LogAnchorpointCli, Verbose, TEXT("Current world will be reloaded because of %s"), *PackageName);
					CurrentWorldAsset = FAssetData(GWorld);
				}
			}
		}
	}

	FUnsavedAssetsTrackerModule& UnsavedTracker = FUnsavedAssetsTrackerModule::Get();
	for (const FString& Filename : UnsavedTracker.GetUnsavedAssets())
	{
		FString PackageName;
		if (FPackageName::TryConvertFilenameToLongPackageName(Filename, PackageName))
		{
			if (UPackage* Package = FindPackage(nullptr, *PackageName))
			{
				UE_LOG(LogAnchorpointCli, Verbose, TEXT("Dirty flag unset for %s"), *PackageName);
				Package->SetDirtyFlag(false);
			}
		}
	}

	if (CurrentWorldAsset.IsValid())
	{
		UE_LOG(LogAnchorpointCli, Verbose, TEXT("Switching to a blank world"));

		GEditor->CreateNewMapForEditing(false);
	}

	RespondToMessage(Message.Id);

	auto WaitForSync = [this](const TArray<FString>& PackageFilenames) { return UpdateSync(PackageFilenames); };
	USourceControlHelpers::ApplyOperationAndReloadPackages(PackageToReload, WaitForSync, true, false);

	if (CurrentWorldAsset.IsValid())
	{
		UE_LOG(LogAnchorpointCli, Verbose, TEXT("Waiting for user input to reload the initial world"));
		const FText Title = NSLOCTEXT("Anchorpoint", "ReloadPromptTitle", "Active Level Changed");
		const FText Content = NSLOCTEXT("Anchorpoint", "ReloadPromptContent", "Anchorpoint changed your active level. Reload the level to see the changes.");
		FString CurrentWorldPackageName = CurrentWorldAsset.PackageName.ToString();

		TSharedRef<SWindow> PopupWindow = OpenMsgDlgInt_NonModal(EAppMsgType::Ok,
		                                                         Content,
		                                                         Title,
		                                                         FOnMsgDlgResult::CreateLambda([CurrentWorldPackageName](const TSharedRef<SWindow>&, EAppReturnType::Type Choice)
		                                                         {
			                                                         UE_LOG(LogAnchorpointCli, Verbose, TEXT("Reloading initial world"));
			                                                         FEditorFileUtils::LoadMap(CurrentWorldPackageName, false, false);
		                                                         }));
		PopupWindow->ShowWindow();

		FDelegateHandle PostTickHandle = FSlateApplication::Get().OnPostTick().AddLambda(
			[WeakWindow = PopupWindow.ToWeakPtr()](float DeltaTime)
			{
				TSharedPtr<SWindow> CurrentModal = FSlateApplication::Get().GetActiveModalWindow();
				if (CurrentModal.IsValid())
				{
					// We have an actual modal in front of us don't hack the focus
					return;
				}

				if (TSharedPtr<SWindow> Window = WeakWindow.Pin())
				{
					Window->HACK_ForceToFront();
				}
			});

		PopupWindow->GetOnWindowClosedEvent().AddLambda(
			[PostTickHandle](const TSharedRef<SWindow>&)
			{
				FSlateApplication::Get().OnPostTick().Remove(PostTickHandle);
			});
	}
}

void UAnchorpointCliConnectSubsystemV1::StopSync(const FAnchorpointConnectMessage& Message)
{
	if (!bSyncInProgress)
	{
		const FString ErrorMessage = TEXT("StopSync received without having a sync in progress");

		UE_LOG(LogAnchorpointCli, Warning, TEXT("%s"), *ErrorMessage);
		RespondToMessage(Message.Id, ErrorMessage);
		return;
	}

	bSyncInProgress = false;
	RespondToMessage(Message.Id);
}

void UAnchorpointCliConnectSubsystemV1::HandleMessage(const FAnchorpointConnectMessage& Message)
{
	const FString& MessageType = Message.Type;
	UE_LOG(LogAnchorpointCli, Verbose, TEXT("Anchorpoint Source Control Provider received message: %s"), *MessageType);

	OnPreMessageHandled.Broadcast(Message);

	if (MessageType == TEXT("files locked") || MessageType == TEXT("files unlocked") || MessageType == TEXT("files outdated") || MessageType == TEXT("files updated"))
	{
		if (TryPatchStatus(OnMessageReceivedPatchStatus, Message))
		{
			UE_LOG(LogAnchorpointCli, Verbose, TEXT("Cached Status was patched for Message: %s"), *MessageType);
			RefreshStatus(false, {});
		}
		else
		{
			ClearStatusCache();
			RefreshStatus(bCanUseStatusCache, bCanUseStatusCache ? TArray<FString>() : Message.Files);
		}
	}
	else if (MessageType == TEXT("project saved"))
	{
		const TOptional<FString> Error = CheckProjectSaveStatus(Message.Files);
		RespondToMessage(Message.Id, Error);
	}
	else if (MessageType == TEXT("files about to change"))
	{
		const TValueOrError<FAnchorpointVersion, FString> CliVersion = AnchorpointCliOperations::GetCliVersion();
		if (CliVersion.HasValue() && CliVersion.GetValue().IsBefore(1,34,0))
		{
			// Note: Pulling can be dangerous, so any unsaved work should prevent the operation.
			const TOptional<FString> Error = CheckProjectSaveStatus({});
			if (Error.IsSet())
			{
				RespondToMessage(Message.Id, Error);
			}
			else
			{
				StartSync(Message);
			}
		}
		else
		{
			//NOTE: In the new workflow, the desktop app will prompt the user for any unsaved work before starting the sync
			StartSync(Message);
		}
	}
	else if (MessageType == TEXT("files changed"))
	{
		StopSync(Message);

		ClearStatusCache();
		RefreshStatus(bCanUseStatusCache, bCanUseStatusCache ? TArray<FString>() : Message.Files);
	}
	else if (MessageType == TEXT("project opened"))
	{
		bCanUseStatusCache = true;

		ClearStatusCache();
		RefreshStatus(bCanUseStatusCache, bCanUseStatusCache ? TArray<FString>() : Message.Files);
	}
	else if (MessageType == TEXT("project closed"))
	{
		bCanUseStatusCache = false;

		ClearStatusCache();
		RefreshStatus(bCanUseStatusCache, bCanUseStatusCache ? TArray<FString>() : Message.Files);
	}
	else if (MessageType == TEXT("project dirty"))
	{
		ClearStatusCache();
		RefreshStatus(bCanUseStatusCache, bCanUseStatusCache ? TArray<FString>() : Message.Files);
	}
	else
	{
		UE_LOG(LogAnchorpointCli, Warning, TEXT("Unknown message type: %s"), *MessageType);
	}
}

void UAnchorpointCliConnectSubsystemV1::RespondToMessage(const FString& Id, TOptional<FString> Error)
{
	const FString ErrorString = Error.Get(TEXT(""));
	UE_LOG(LogAnchorpointCli, Verbose, TEXT("Responding to message %s with error %s"), *Id, *ErrorString);

	FAnchorpointCliConnectResponse Response;
	Response.Id = Id;
	Response.Error = ErrorString;

	FString JsonMessage;
	FJsonObjectConverter::UStructToJsonObjectString<FAnchorpointCliConnectResponse>(Response, JsonMessage, 0, 0, 0, nullptr, false);

	Process->SendWhenReady(JsonMessage);
}

void UAnchorpointCliConnectSubsystemV1::OnProcessUpdated()
{
	FString StringOutput;
	TArray<uint8> BinaryOutput;

	Process->GetStdOutData(StringOutput, BinaryOutput);

	if (StringOutput.IsEmpty())
	{
		return;
	}

	UE_LOG(LogAnchorpointCli, Verbose, TEXT("Listener output: %s"), *StringOutput);

	if (StringOutput.TrimStartAndEnd().EndsWith(TEXT("disconnected"), ESearchCase::IgnoreCase))
	{
		UE_LOG(LogAnchorpointCli, Warning, TEXT("CLI connection lost"));

		ToastConnectionState(false);

		if (Process)
		{
			Process->Cancel();
		}

		return;
	}

	TOptional<TArray<FAnchorpointConnectMessage>> ParsedMessages = FAnchorpointConnectMessage::ParseStringToMessages(StringOutput);

	if (ParsedMessages.IsSet())
	{
		// We only clear the stderr data if we successfully parsed the message,
		// otherwise we might lose important information when longer messages are split into multiple parts
		Process->ClearStdOutData();

		UE_LOG(LogAnchorpointCli, Verbose, TEXT("Anchorpoint Source Control Provider parsed %s messages"), *LexToString(ParsedMessages->Num()));
		for (const FAnchorpointConnectMessage& Message : ParsedMessages.GetValue())
		{
			HandleMessage(Message);
		}
	}
	else
	{
		UE_LOG(LogAnchorpointCli, VeryVerbose, TEXT("Failed to parse message: %s"), *StringOutput);
	}
}

bool UAnchorpointCliConnectSubsystemV1::UpdateSync(const TArray<FString>& PackageFilenames)
{
	float TimeElapsed = 0.0f;

	constexpr float TimeOut = 1800.0f; // 30 minutes
	constexpr float TimeStep = 1.0f;

	while (bSyncInProgress)
	{
		FPlatformProcess::Sleep(TimeStep);
		TimeElapsed += TimeStep;
		UE_LOG(LogAnchorpointCli, VeryVerbose, TEXT("Sync in progress for %f seconds"), TimeElapsed);

		if (TimeElapsed > TimeOut)
		{
			UE_LOG(LogAnchorpointCli, Error, TEXT("Sync timed out"));
			bSyncInProgress = false;
		}
	}

	return true;
}

void UAnchorpointCliConnectSubsystemV1::OnFakeAnchorpointCliMessage(const TArray<FString>& Params, UWorld* InWorld, FOutputDevice& Ar)
{
	const FString FakeMessage = FString::Join(Params, TEXT(" "));

	UE_LOG(LogAnchorpointCli, Warning, TEXT("Simulating fake message: %s"), *FakeMessage);

	FAnchorpointConnectMessage Message;
	if (FJsonObjectConverter::JsonObjectStringToUStruct(FakeMessage, &Message))
	{
		HandleMessage(Message);
	}
	else
	{
		UE_LOG(LogAnchorpointCli, Error, TEXT("Failed to parse fake message: %s"), *FakeMessage);
	}
}

void UAnchorpointCliConnectSubsystemV1::OnLevelEditorCreated(TSharedPtr<ILevelEditor> LevelEditor)
{
	UToolMenu* LevelEditorStatusBar = UToolMenus::Get()->ExtendMenu("LevelEditor.StatusBar.ToolBar");
	FToolMenuSection& Section = LevelEditorStatusBar->FindOrAddSection("SourceControl");

	TSharedRef<SBox> StatusImage = SNew(SBox)
		.HAlign(HAlign_Center)
		[
			SNew(SImage)
			.DesiredSizeOverride(CoreStyleConstants::Icon16x16)
			.Image_UObject(this, &UAnchorpointCliConnectSubsystemV1::GetDrawerIcon)
			.OnMouseButtonDown_Lambda([](const FGeometry&, const FPointerEvent& PointerEvent)
			{
				AnchorpointCliOperations::ShowInAnchorpoint();

				return FReply::Handled();
			})
			.ToolTipText_UObject(this, &UAnchorpointCliConnectSubsystemV1::GetDrawerText)
		];

	FToolMenuEntry StatusIconEntry = FToolMenuEntry::InitWidget("AnchorpointStatus", StatusImage, FText::GetEmpty(), true, false);
	Section.AddEntry(StatusIconEntry);
}

const FSlateBrush* UAnchorpointCliConnectSubsystemV1::GetDrawerIcon() const
{
	FAnchorpointCliModule& CliModule = FAnchorpointCliModule::Get();
	const bool bUsesAnchorpoint = CliModule.IsCurrentProvider();

	if (bUsesAnchorpoint && !IsProjectConnected())
	{
		return FAppStyle::GetBrush(TEXT("MessageLog.Warning"));
	}

	return nullptr;
}

FText UAnchorpointCliConnectSubsystemV1::GetDrawerText() const
{
	FAnchorpointCliModule& CliModule = FAnchorpointCliModule::Get();
	const bool bUsesAnchorpoint = CliModule.IsCurrentProvider();

	if (bUsesAnchorpoint && !IsProjectConnected())
	{
		return NSLOCTEXT("Anchorpoint", "DrawerDisconnected", "Keep the Anchorpoint project open (or minimized) to maintain better connectivity.");
	}

	return FText::GetEmpty();
}
