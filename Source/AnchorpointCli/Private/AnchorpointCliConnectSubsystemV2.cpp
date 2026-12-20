// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#include "AnchorpointCliConnectSubsystemV2.h"

#include <Dom/JsonObject.h>
#include <Serialization/JsonReader.h>
#include <Serialization/JsonSerializer.h>

#include "AnchorpointCli.h"
#include "AnchorpointCliLog.h"
#include "AnchorpointCliOperations.h"
#include "AnchorpointCliProcess.h"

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

		FString Type; Object->TryGetStringField(TEXT("type"), Type);

		if (Type == TEXT("event"))
		{
			HandleEvent(Object);
		}

		if (Type == TEXT("result"))
		{
			UE_LOG(LogAnchorpointCli, Display, TEXT("Watch finished: %s"), *Line);
		}
	}
}
