// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#include "AnchorpointCliCommands.h"

#include <Serialization/JsonSerializer.h>
#include <Async/Async.h>
#include <ProfilingDebugging/ScopedTimers.h>

#include "AnchorpointCli.h"
#include "AnchorpointCliLog.h"
#include "AnchorpointCliProcess.h"

namespace
{
	// Clamp output to the first '{' and last '}' or ('[' and ']') to discard corrupted messages around the JSON payload
	void ClampToJsonObject(FString& InOutString)
	{
		const int32 FirstBrace = InOutString.Find(TEXT("{"));
		const int32 FirstBracket = InOutString.Find(TEXT("["));

		// Pick whichever container opens first, treating a missing opener as "never opens" so it always loses
		auto OpenPos = [](int32 Index) { return Index == INDEX_NONE ? MAX_int32 : Index; };
		const bool bIsObject = OpenPos(FirstBrace) < OpenPos(FirstBracket);
		const TCHAR* StartToken = bIsObject ? TEXT("{") : TEXT("[");
		const TCHAR* EndToken = bIsObject ? TEXT("}") : TEXT("]");

		const int32 Start = InOutString.Find(StartToken, ESearchCase::CaseSensitive, ESearchDir::FromStart);
		const int32 End = InOutString.Find(EndToken, ESearchCase::CaseSensitive, ESearchDir::FromEnd);

		if (End > Start)
		{
			InOutString = InOutString.Mid(Start, End - Start + 1);
		}
	}
}

bool FCliResult::DidSucceed() const
{
	return ReturnCode.IsSet() && ReturnCode.GetValue() == 0;
}

TSharedPtr<FJsonObject> FCliResult::OutputAsJsonObject() const
{
	TSharedPtr<FJsonObject> JsonObject = nullptr;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(OutputString);
	FJsonSerializer::Deserialize(Reader, JsonObject);

	return JsonObject;
}

TArray<TSharedPtr<FJsonValue>> FCliResult::OutputAsJsonArray() const
{
	TArray<TSharedPtr<FJsonValue>> JsonArray;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(OutputString);
	FJsonSerializer::Deserialize(Reader, JsonArray);

	return JsonArray;
}

FString FCliResult::GetBestError() const
{
	TSharedPtr<FJsonObject> JsonOutput = OutputAsJsonObject();

	if (JsonOutput.IsValid())
	{
		FString LastError;
		bool bHasErrorField = JsonOutput->TryGetStringField(TEXT("error"), LastError);

		if (bHasErrorField)
		{
			FString Hint;
			if (JsonOutput->TryGetStringField(TEXT("hint"), Hint))
			{
				return FString::Printf(TEXT("%s (%s)"), *LastError, *Hint);
			}

			return LastError;
		}
	}

	if (ReturnCode.IsSet() && ReturnCode.GetValue() != 0)
	{
		return FString::Printf(TEXT("Process failed with code %d"), ReturnCode.GetValue());
	}

	return {};
}

FCliParameters::FCliParameters(const FString& InCommand)
	: Command(InCommand)
{
}

FCliParametersV2::FCliParametersV2(const FString& InCommand)
	: Command(InCommand)
{
}

FString AnchorpointCliCommands::ConvertCommandToIni(const FString& InCommand, bool bPrintConfig /* = false */, bool bJsonOutput /* = true */)
{
	TArray<FString> Result;

	// config printing is only used by automated tests
	if (bPrintConfig)
	{
		Result.Add(TEXT("print-config=true"));
	}

	// Add the default parameters
	Result.Add(FString::Printf(TEXT("cwd=\"%s\""), *FPaths::ConvertRelativePathToFull(FPaths::ProjectDir())));

	if (bJsonOutput)
	{
		Result.Add(TEXT("json=true"));
	}

	Result.Add(TEXT("apiVersion=1"));

	FString CurrentKey;
	TArray<FString> CurrentCommands;
	TMap<FString, TArray<FString>> ValuesMap;
	const TCHAR* CommandLine = *InCommand;

	FString Token;
	while (FParse::Token(CommandLine, Token, true))
	{
		if (Token.RemoveFromStart(TEXT("--")))
		{
			CurrentKey = Token;
			ValuesMap.Add(CurrentKey, {});
		}
		else if (CurrentKey.IsEmpty())
		{
			CurrentCommands.Add(Token);
			Result.Add(FString::Printf(TEXT("[%s]"), *FString::Join(CurrentCommands, TEXT("."))));
		}
		else
		{
			ValuesMap[CurrentKey].Add(FString::Printf(TEXT("\"%s\""), *Token));;
		}
	}

	// Order doesn't matter but to match the output of --print-config, we sort them alphabeticaly 
	ValuesMap.KeySort(TLess<FString>());

	for (const TTuple<FString, TArray<FString>>& ValuePair : ValuesMap)
	{
		FString Line = FString::Printf(TEXT("%s="), *ValuePair.Key);

		if (ValuePair.Value.IsEmpty())
		{
			Line.Appendf(TEXT("true"));
		}
		else if (ValuePair.Value.Num() == 1)
		{
			Line.Appendf(TEXT("%s"), *ValuePair.Value[0]);
		}
		else if (ValuePair.Value.Num() > 1)
		{
			Line.Appendf(TEXT("[%s]"), *FString::Join(ValuePair.Value, TEXT(", ")));
		}

		Result.Add(Line);
	}

	return FString::Join(Result, LINE_TERMINATOR);
}

FCliResult AnchorpointCliCommands::RunApCommand(const FCliParameters& InParameters)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(RunApCli);

	UE_SCOPED_TIMER(TEXT("AnchorpointCliCommands::RunApCommand"), LogAnchorpointCli, Verbose);

	TSharedRef<FAnchorpointCliProcess> Process = MakeShared<FAnchorpointCliProcess>();

	Process->Launch(InParameters);

	bool bProcessIsRunning = true;
	bool bEarlyOutRequested = false;
	while (bProcessIsRunning && !bEarlyOutRequested)
	{
		bProcessIsRunning = Process->IsRunning();

		FString StdErrString;
		TArray<uint8> StdErrBinary;
		Process->GetStdErrData(StdErrString, StdErrBinary);

		bEarlyOutRequested = InParameters.OnProcessUpdate && InParameters.OnProcessUpdate(Process, StdErrString);
	}

	if (bProcessIsRunning)
	{
		// If the process is still running, it means we exited early due to the OnProcessUpdate callback
		// So we let the process run to completion on a separated thread
		AsyncTask(ENamedThreads::AnyHiPriThreadHiPriTask,
		          [Process]()
		          {
			          while (Process->IsRunning()) { continue; }
		          });
	}

	FCliResult Result = Process->GetResult(InParameters.bUseStdErrOutput);

	if (InParameters.bRequestJsonOutput)
	{
		ClampToJsonObject(Result.OutputString);
	}

	UE_LOG(LogAnchorpointCli, Verbose, TEXT("CLI output: %s"), *Result.OutputString);

	return Result;
}

FCliResult AnchorpointCliCommands::RunApCommandV2(const FCliParametersV2& InParameters)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(RunApCliV2);

	UE_SCOPED_TIMER(TEXT("AnchorpointCliCommands::RunApCommandV2"), LogAnchorpointCli, Verbose);

	TSharedRef<FAnchorpointCliProcess> Process = MakeShared<FAnchorpointCliProcess>();

	if (!Process->Launch(InParameters))
	{
		FCliResult Result;
		Result.ReturnCode = -1;
		return Result;
	}

	while (Process->IsRunning())
	{
		FPlatformProcess::Sleep(0.01f);
	}

	// NOTE: The CLI V2 prints its JSON result to stdout
	FCliResult Result = Process->GetResult(false);

	UE_LOG(LogAnchorpointCli, Verbose, TEXT("CLI output: %s"), *Result.OutputString);

	return Result;
}

FCliResult AnchorpointCliCommands::RunGitCommand(const FString& InCommand, bool bUseBinaryData /* = false */)
{
	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		// Note: The CLI V2 has no git passthrough, every operation should use a dedicated CLI V2 command instead
		checkNoEntry();

		FCliResult Result;
		Result.ReturnCode = -1;
		return Result;
	}

	FCliParameters Parameters = {FString::Printf(TEXT("git --command \"%s\""), *InCommand)};
	Parameters.bRequestJsonOutput = false;
	Parameters.bUseStdErrOutput = false;
	Parameters.bUseBinaryOutput = bUseBinaryData;

	return RunApCommand(Parameters);
}