// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#include "AnchorpointCliOperationsV2.h"

#include <Dom/JsonObject.h>
#include <Dom/JsonValue.h>
#include <HAL/FileManager.h>

#include "AnchorpointCliCommands.h"
#include "AnchorpointCliProcess.h"

namespace
{
	EAnchorpointFileOperation FileOperationFromString(const FString& InString)
	{
		if (InString == TEXT("added"))
		{
			return EAnchorpointFileOperation::Added;
		}
		if (InString == TEXT("untracked"))
		{
			return EAnchorpointFileOperation::Added;
		}
		if (InString == TEXT("modified"))
		{
			return EAnchorpointFileOperation::Modified;
		}
		if (InString == TEXT("deleted"))
		{
			return EAnchorpointFileOperation::Deleted;
		}
		if (InString == TEXT("renamed"))
		{
			return EAnchorpointFileOperation::Renamed;
		}
		if (InString == TEXT("conflicted"))
		{
			return EAnchorpointFileOperation::Conflicted;
		}

		return EAnchorpointFileOperation::Invalid;
	}
}

TValueOrError<bool, FString> AnchorpointCliOperationsV2::IsLoggedIn()
{
	FString AuthCommand = TEXT("auth status");
	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(AuthCommand);

	// Note: The CLI V2 exits with `not_signed_in` (4) when nobody is signed in, which is an answer rather than a failure
	constexpr int NotSignedInExitCode = 4;
	if (ProcessOutput.ReturnCode.Get(0) == NotSignedInExitCode)
	{
		return MakeValue(false);
	}

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	return MakeValue(true);
}

TValueOrError<FAnchorpointConflictStatus, FString> AnchorpointCliOperationsV2::GetConflictStatus(const FString& InFile)
{
	FString ConflictCommand = TEXT("conflicts list");
	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(ConflictCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	// Example output: {"conflicts":[{"path":"Content/Hero.uasset",...}]}
	TSharedPtr<FJsonObject> Object = ProcessOutput.OutputAsJsonObject();
	if (!Object.IsValid() || !Object->HasTypedField<EJson::Array>(TEXT("conflicts")))
	{
		return MakeError(TEXT("Failed to parse output to JSON."));
	}

	for (const TSharedPtr<FJsonValue>& Conflict : Object->GetArrayField(TEXT("conflicts")))
	{
		const TSharedPtr<FJsonObject> ConflictObject = Conflict->AsObject();
		if (!ConflictObject.IsValid())
		{
			continue;
		}

		FString Path; ConflictObject->TryGetStringField(TEXT("path"), Path);

		if (Path != AnchorpointCliOperations::ConvertFullPathToApInternal(InFile))
		{
			continue;
		}

		FAnchorpointConflictStatus ConflictStatus = {};
		ConflictStatus.CommonAncestorFileId = TEXT("base");
		ConflictStatus.CommonAncestorFilename = InFile;
		ConflictStatus.RemoteFileId = TEXT("theirs");
		ConflictStatus.RemoteFilename = InFile;
		return MakeValue(ConflictStatus);
	}

	// No matching entry means no conflict
	FAnchorpointConflictStatus NoConflictStatus = {};
	return MakeValue(NoConflictStatus);
}

TValueOrError<FString, FString> AnchorpointCliOperationsV2::DownloadFileViaCommitId(const FString& InCommitId, const FString& InFile, const FString& Destination)
{
	const FString FullPath = FPaths::ConvertRelativePathToFull(Destination);
	const FString RelativePath = AnchorpointCliOperations::ConvertFullPathToApInternal(InFile);

	TArray<FString> DownloadParameters;

	if (InCommitId == TEXT("base") || InCommitId == TEXT("theirs"))
	{
		DownloadParameters.Add(TEXT("conflicts show"));
		DownloadParameters.Add(FString::Printf(TEXT("\"%s\""), *RelativePath));
		DownloadParameters.Add(FString::Printf(TEXT("--side=%s"), *InCommitId));
	}
	else
	{
		DownloadParameters.Add(TEXT("files show"));
		DownloadParameters.Add(FString::Printf(TEXT("\"%s\""), *InCommitId));
		DownloadParameters.Add(FString::Printf(TEXT("\"%s\""), *RelativePath));
	}

	DownloadParameters.Add(FString::Printf(TEXT("--output=\"%s\""), *FullPath));
	// Note: The CLI V2 requires the output folder to exist
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(FullPath), true);

	const FString DownloadCommand = FString::Join(DownloadParameters, TEXT(" "));

	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(DownloadCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FString, FString> AnchorpointCliOperationsV2::DownloadFileViaOID(const FString& InOID, const FString& InFile, const FString& Destination)
{
	// Note: The CLI V2 has no command to download files by object id, they are downloaded by revision instead (see DownloadFileViaCommitId)
	checkNoEntry();

	return MakeError(TEXT("Downloading files by object id is not supported by the Anchorpoint CLI V2"));
}

TValueOrError<FString, FString> AnchorpointCliOperationsV2::MarkConflictSolved(const TArray<FString>& InFiles)
{
	FString ResolveCommand = TEXT("conflicts resolve --as-is");
	FCliParametersV2 Parameters = {ResolveCommand};

	for (const FString& File : InFiles)
	{
		Parameters.Paths.Add(AnchorpointCliOperations::ConvertFullPathToApInternal(File));
	}

	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(Parameters);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FString, FString> AnchorpointCliOperationsV2::GetCurrentCommitId()
{
	FString HistoryCommand = TEXT("history log --count=1");
	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(HistoryCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	// Example output: {"commits":[{"id":"a68dbe41...","author":"...","subject":"...","timestamp":1789654835}]}
	TSharedPtr<FJsonObject> Object = ProcessOutput.OutputAsJsonObject();
	if (!Object.IsValid() || !Object->HasTypedField<EJson::Array>(TEXT("commits")))
	{
		return MakeError(TEXT("Failed to parse output to JSON."));
	}

	const TArray<TSharedPtr<FJsonValue>>& Commits = Object->GetArrayField(TEXT("commits"));
	const TSharedPtr<FJsonObject> HeadCommit = !Commits.IsEmpty() ? Commits[0]->AsObject() : nullptr;
	const FString CommitId = HeadCommit.IsValid() ? HeadCommit->GetStringField(TEXT("id")) : TEXT("");
	if (CommitId.IsEmpty())
	{
		return MakeError(TEXT("No commit id received"));
	}

	return MakeValue(CommitId);
}

TValueOrError<int32, FString> AnchorpointCliOperationsV2::CompareCommits(const FString& InCommitId, const FString& InOtherCommitId)
{
	// Note: The CLI V2 has no command to compare commits yet
	checkNoEntry();

	return MakeError(TEXT("Comparing commits is not supported by the Anchorpoint CLI V2"));
}

TValueOrError<FAnchorpointFileStates, FString> AnchorpointCliOperationsV2::GetChangedFiles(const FString& InBaseCommitId, const FString& InTargetCommitId, const TArray<FString>& InFiles)
{
	TArray<FString> DiffParameters;
	DiffParameters.Add(TEXT("history diff"));
	DiffParameters.Add(FString::Printf(TEXT("--rev=\"%s..%s\""), *InBaseCommitId, *InTargetCommitId));

	const FString DiffCommand = FString::Join(DiffParameters, TEXT(" "));

	FCliParametersV2 Parameters = {DiffCommand};

	for (const FString& File : InFiles)
	{
		Parameters.Paths.Add(AnchorpointCliOperations::ConvertFullPathToApInternal(File));
	}

	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(Parameters);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	// Example output: {"files":[{"path":"Game/Content/Maps/Main.umap","status":"modified","from":null,...}]}
	TSharedPtr<FJsonObject> Object = ProcessOutput.OutputAsJsonObject();
	if (!Object.IsValid() || !Object->HasTypedField<EJson::Array>(TEXT("files")))
	{
		return MakeError(TEXT("Failed to parse output to JSON."));
	}

	FAnchorpointFileStates Result;
	for (const TSharedPtr<FJsonValue>& File : Object->GetArrayField(TEXT("files")))
	{
		const TSharedPtr<FJsonObject> FileObject = File->AsObject();
		if (!FileObject.IsValid())
		{
			continue;
		}

		FString Path; FileObject->TryGetStringField(TEXT("path"), Path);
		FString Status; FileObject->TryGetStringField(TEXT("status"), Status);
		FString FromPath; FileObject->TryGetStringField(TEXT("from"), FromPath);

		if (Path.IsEmpty() || Status.IsEmpty())
		{
			continue;
		}

		const EAnchorpointFileOperation Operation = FileOperationFromString(Status);

		// Note: Renames are reported as a delete of the old path and an add of the new one, same as `git diff --no-renames`
		if (Operation == EAnchorpointFileOperation::Renamed)
		{
			if (!FromPath.IsEmpty())
			{
				Result.Add(AnchorpointCliOperations::ConvertApInternalToFull(FromPath), EAnchorpointFileOperation::Deleted);
			}
			if (!Path.IsEmpty())
			{
				Result.Add(AnchorpointCliOperations::ConvertApInternalToFull(Path), EAnchorpointFileOperation::Added);
			}
			continue;
		}

		Result.Add(AnchorpointCliOperations::ConvertApInternalToFull(Path), Operation);
	}

	return MakeValue(Result);
}
