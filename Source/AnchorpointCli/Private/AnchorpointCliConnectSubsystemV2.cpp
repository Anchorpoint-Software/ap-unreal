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
