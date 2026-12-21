// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#include "AnchorpointCliConnectSubsystemV2.h"

#include <Dom/JsonObject.h>
#include <Serialization/JsonReader.h>
#include <Serialization/JsonSerializer.h>

#include "AnchorpointCli.h"
#include "AnchorpointCliLog.h"
#include "AnchorpointCliOperations.h"
#include "AnchorpointCliOperationsV2.h"
#include "AnchorpointCliProcess.h"

namespace
{
	EAnchorpointFilesChange FilesChangeFromEvent(const FString& InEventName)
	{
		if (InEventName == TEXT("lock_acquired"))
		{
			return EAnchorpointFilesChange::Locked;
		}

		if (InEventName == TEXT("lock_released"))
		{
			return EAnchorpointFilesChange::Unlocked;
		}

		if (InEventName == TEXT("lock_concluded"))
		{
			return EAnchorpointFilesChange::Unlocked;
		}

		if (InEventName == TEXT("file_outdated"))
		{
			return EAnchorpointFilesChange::Outdated;
		}

		if (InEventName == TEXT("file_current"))
		{
			return EAnchorpointFilesChange::Updated;
		}

		return EAnchorpointFilesChange::Invalid;
	}
}

bool UAnchorpointCliConnectSubsystemV2::ShouldCreateSubsystem(UObject* Outer) const
{
	return FAnchorpointCliModule::Get().IsCliV2();
}

bool UAnchorpointCliConnectSubsystemV2::LaunchProcess()
{
	const FString WatchCommand = FString::Printf(TEXT("watch --parent %u"), FPlatformProcess::GetCurrentProcessId());

	Process = MakeShared<FAnchorpointCliProcess>();
	return Process->Launch(FCliParametersV2(WatchCommand));
}

void UAnchorpointCliConnectSubsystemV2::OnProcessUpdated()
{
	FString StringOutput;
	TArray<uint8> BinaryOutput;

	Process->GetStdOutData(StringOutput, BinaryOutput);

	FString Remainder;
	const TArray<FString> Lines = SplitJsonObjects(StringOutput, Remainder);
	// NOTE: Nothing complete was received yet, or the last event is incomplete. Abort to keep the output data for the next update
	if (Lines.IsEmpty() || !Remainder.IsEmpty())
	{
		return;
	}

	Process->ClearStdOutData();

	UE_LOG(LogAnchorpointCli, Verbose, TEXT("Watch output: %s"), *StringOutput);

	for (const FString& Line : Lines)
	{
		TSharedPtr<FJsonObject> Object;
		TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Line);
		if (!FJsonSerializer::Deserialize(Reader, Object) || !Object.IsValid())
		{
			UE_LOG(LogAnchorpointCli, Warning, TEXT("Failed to parse watch output: %s"), *Line);
			continue;
		}

		const FString Type = JsonHelpers::GetStringField(Object, TEXT("type"));

		if (Type == TEXT("event"))
		{
			HandleEvent(Object);
		}

		if (Type == TEXT("result"))
		{
			bCanUseStatusCache = false;
			ClearStatusCache();

			UE_LOG(LogAnchorpointCli, Display, TEXT("Watch finished: %s"), *Line);
		}
	}
}

void UAnchorpointCliConnectSubsystemV2::HandleEvent(const TSharedPtr<FJsonObject>& InEvent)
{
	const FString EventName = JsonHelpers::GetStringField(InEvent, TEXT("event"));

	UE_LOG(LogAnchorpointCli, Verbose, TEXT("Anchorpoint Source Control Provider received watch event: %s"), *EventName);

	if (EventName == TEXT("started"))
	{
		bCanUseStatusCache = true;

		ClearStatusCache();
		RefreshStatus(bCanUseStatusCache, {});
	}

	if (EventName == TEXT("watch_failed"))
	{
		const FString Reason = JsonHelpers::GetStringField(InEvent, TEXT("message"));

		bCanUseStatusCache = false;
		ClearStatusCache();

		UE_LOG(LogAnchorpointCli, Error, TEXT("Anchorpoint watch cannot watch the files: %s"), *Reason);
	}

	if (EventName == TEXT("lock_acquired")
		|| EventName == TEXT("lock_released")
		|| EventName == TEXT("lock_concluded")
		|| EventName == TEXT("file_outdated")
		|| EventName == TEXT("file_current"))
	{
		ensureAlways(bCanUseStatusCache);

		const FString Path = JsonHelpers::GetStringField(InEvent, TEXT("path"));
		const TArray<FString> Files = {AnchorpointCliOperations::ConvertApInternalToFull(Path)};

		const EAnchorpointFilesChange ChangeType = FilesChangeFromEvent(EventName);
		OnPreMessageHandled.Broadcast(ChangeType, Files);

		if (TryPatchStatus(OnMessageReceivedPatchStatus, ChangeType, Files))
		{
			UE_LOG(LogAnchorpointCli, Verbose, TEXT("Cached Status was patched for event: %s"), *EventName);
			RefreshStatus(false, {});
		}
		else
		{
			ClearStatusCache();
			RefreshStatus(true, {});
		}
	}

	if (EventName == TEXT("changes")
		|| EventName == TEXT("head")
		|| EventName == TEXT("branch")
		|| EventName == TEXT("remote")
		|| EventName == TEXT("locks_state")
		|| EventName == TEXT("operation"))
	{
		ensureAlways(bCanUseStatusCache);

		ClearStatusCache();
		RefreshStatus(true, {});
	}
}

