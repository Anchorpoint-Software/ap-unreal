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

TValueOrError<FString, FString> AnchorpointCliOperationsV2::GetCurrentUser()
{
	FString AuthCommand = TEXT("auth status");
	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(AuthCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	// Example output: {"signed_in":true,"server":"https://dev.anchorpoint.app","name":"John Doe","email":"john@doe.com","auth_mode":"oidc"}
	TSharedPtr<FJsonObject> Object = ProcessOutput.OutputAsJsonObject();
	if (!Object.IsValid())
	{
		return MakeError(TEXT("Failed to parse output to JSON."));
	}

	FString Email; Object->TryGetStringField(TEXT("email"), Email);
	if (Email.IsEmpty())
	{
		return MakeError(TEXT("Could not find current user"));
	}

	return MakeValue(Email);
}

TValueOrError<TMap<FString, FString>, FString> AnchorpointCliOperationsV2::GetUsers()
{
	FString MemberCommand = TEXT("member list");
	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(MemberCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	// Example output: {"members":[{"name":"John Doe","email":"john@doe.com","role":"Owner",...}],"invitations":[]}
	TSharedPtr<FJsonObject> Object = ProcessOutput.OutputAsJsonObject();
	if (!Object.IsValid() || !Object->HasTypedField<EJson::Array>(TEXT("members")))
	{
		return MakeError(TEXT("Failed to parse output to JSON."));
	}

	TMap<FString, FString> Users;
	for (const TSharedPtr<FJsonValue>& Member : Object->GetArrayField(TEXT("members")))
	{
		const TSharedPtr<FJsonObject> MemberObject = Member->AsObject();
		if (!MemberObject.IsValid())
		{
			continue;
		}

		FString Email; MemberObject->TryGetStringField(TEXT("email"), Email);
		FString Name; MemberObject->TryGetStringField(TEXT("name"), Name);

		if (Email.IsEmpty() || Name.IsEmpty())
		{
			continue;
		}

		Users.Add(Email, Name);
	}

	return MakeValue(Users);
}

TValueOrError<FAnchorpointStatus, FString> AnchorpointCliOperationsV2::GetStatus(const TArray<FString>& InFiles)
{
	FString StatusCommand = TEXT("status");
	FCliParametersV2 Parameters = {StatusCommand};

	for (const FString& File : InFiles)
	{
		if (AnchorpointCliOperations::IsUnderRepositoryPath(File))
		{
			Parameters.Paths.Add(AnchorpointCliOperations::ConvertFullPathToApInternal(File));
		}
	}

	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(Parameters);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	// Example output: {"vcs":"git","branch":"main","changes":[{"path":"Content/Hero.uasset","status":"modified","staged":false,"from":null}],"outdated":[{"path":"Content/Map.umap",...}]}
	TSharedPtr<FJsonObject> Object = ProcessOutput.OutputAsJsonObject();
	if (!Object.IsValid() || !Object->HasTypedField<EJson::Array>(TEXT("changes")) || !Object->HasTypedField<EJson::Array>(TEXT("outdated")))
	{
		return MakeError(TEXT("Failed to parse output to JSON."));
	}

	FAnchorpointStatus Status;
	Object->TryGetStringField(TEXT("branch"), Status.CurrentBranch);

	for (const TSharedPtr<FJsonValue>& Change : Object->GetArrayField(TEXT("changes")))
	{
		const TSharedPtr<FJsonObject> ChangeObject = Change->AsObject();
		if (!ChangeObject.IsValid())
		{
			continue;
		}

		FString Path; ChangeObject->TryGetStringField(TEXT("path"), Path);
		FString FileStatus; ChangeObject->TryGetStringField(TEXT("status"), FileStatus);
		FString FromPath; ChangeObject->TryGetStringField(TEXT("from"), FromPath);
		bool bStaged = false; ChangeObject->TryGetBoolField(TEXT("staged"), bStaged);

		if (Path.IsEmpty() || FileStatus.IsEmpty())
		{
			continue;
		}

		const EAnchorpointFileOperation Operation = FileOperationFromString(FileStatus);
		FAnchorpointFileStates& FileStates = bStaged ? Status.Staged : Status.NotStaged;

		// Note: Renames are reported as a delete of the old path and an add of the new one, same as `git diff --no-renames`
		if (Operation == EAnchorpointFileOperation::Renamed)
		{
			FileStates.Add(AnchorpointCliOperations::ConvertApInternalToFull(FromPath), EAnchorpointFileOperation::Deleted);
			FileStates.Add(AnchorpointCliOperations::ConvertApInternalToFull(Path), EAnchorpointFileOperation::Added);
			continue;
		}

		FileStates.Add(AnchorpointCliOperations::ConvertApInternalToFull(Path), Operation);
	}

	for (const TSharedPtr<FJsonValue>& OutdatedFile : Object->GetArrayField(TEXT("outdated")))
	{
		const TSharedPtr<FJsonObject> OutdatedObject = OutdatedFile->AsObject();
		if (!OutdatedObject.IsValid())
		{
			continue;
		}

		FString Path; OutdatedObject->TryGetStringField(TEXT("path"), Path);

		if (Path.IsEmpty())
		{
			continue;
		}

		Status.Outdated.Add(AnchorpointCliOperations::ConvertApInternalToFull(Path));
	}

	TValueOrError<FAnchorpointLocks, FString> LocksResult = AnchorpointCliOperationsV2::GetLockedFiles();
	if (LocksResult.HasError())
	{
		return MakeError(LocksResult.StealError());
	}

	Status.Locked = LocksResult.StealValue();

	return MakeValue(Status);
}

TValueOrError<FAnchorpointLocks, FString> AnchorpointCliOperationsV2::GetLockedFiles()
{
	FString LockCommand = TEXT("lock list");
	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(LockCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	// Example output: {"locks":[{"id":"<id>","path":"Content/Hero.uasset","holder_name":"John Doe","holder_email":"john@doe.com",...}]}
	TSharedPtr<FJsonObject> Object = ProcessOutput.OutputAsJsonObject();
	if (!Object.IsValid() || !Object->HasTypedField<EJson::Array>(TEXT("locks")))
	{
		return MakeError(TEXT("Failed to parse output to JSON."));
	}

	FAnchorpointLocks Locks;
	for (const TSharedPtr<FJsonValue>& Lock : Object->GetArrayField(TEXT("locks")))
	{
		const TSharedPtr<FJsonObject> LockObject = Lock->AsObject();
		if (!LockObject.IsValid())
		{
			continue;
		}

		FString Path; LockObject->TryGetStringField(TEXT("path"), Path);
		FString LockedBy; LockObject->TryGetStringField(TEXT("holder_email"), LockedBy);

		if (Path.IsEmpty() || LockedBy.IsEmpty())
		{
			continue;
		}

		Locks.Add(AnchorpointCliOperations::ConvertApInternalToFull(Path), LockedBy);
	}

	return MakeValue(Locks);
}

TValueOrError<FAnchorpointOutdated, FString> AnchorpointCliOperationsV2::GetOutdatedFiles()
{
	TValueOrError<FAnchorpointStatus, FString> StatusResult = GetStatus({});
	if (StatusResult.HasError())
	{
		return MakeError(StatusResult.StealError());
	}

	return MakeValue(StatusResult.GetValue().Outdated);
}

TValueOrError<FString, FString> AnchorpointCliOperationsV2::LockFiles(const TArray<FString>& InFiles)
{
	FString LockCommand = TEXT("lock acquire");
	FCliParametersV2 Parameters = {LockCommand};

	for (const FString& File : InFiles)
	{
		if (!AnchorpointCliOperations::IsUnderRepositoryPath(File))
		{
			return MakeError(FString::Printf(TEXT("Cannot lock file outside the Anchorpoint project: %s"), *File));
		}

		Parameters.Paths.Add(AnchorpointCliOperations::ConvertFullPathToApInternal(File));
	}

	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(Parameters);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FString, FString> AnchorpointCliOperationsV2::UnlockFiles(const TArray<FString>& InFiles)
{
	if (InFiles.IsEmpty())
	{
		// Note: Without any paths, the CLI V2 would release every lock we hold
		return MakeValue(TEXT("No files to unlock"));
	}

	FString UnlockCommand = TEXT("lock release");
	FCliParametersV2 Parameters = {UnlockCommand};

	for (const FString& File : InFiles)
	{
		if (!AnchorpointCliOperations::IsUnderRepositoryPath(File))
		{
			return MakeError(FString::Printf(TEXT("Cannot unlock file outside the Anchorpoint project: %s"), *File));
		}

		Parameters.Paths.Add(AnchorpointCliOperations::ConvertFullPathToApInternal(File));
	}

	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(Parameters);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FString, FString> AnchorpointCliOperationsV2::Revert(const TArray<FString>& InFiles)
{
	FString RevertCommand = TEXT("files revert --yes");
	FCliParametersV2 Parameters = {RevertCommand};

	for (const FString& File : InFiles)
	{
		if (!AnchorpointCliOperations::IsUnderRepositoryPath(File))
		{
			return MakeError(FString::Printf(TEXT("Cannot revert file outside the Anchorpoint project: %s"), *File));
		}

		Parameters.Paths.Add(AnchorpointCliOperations::ConvertFullPathToApInternal(File));
	}

	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(Parameters);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FString, FString> AnchorpointCliOperationsV2::SubmitFiles(const TArray<FString>& InFiles, const FString& InMessage)
{
	const FString EscapedMessage = InMessage.ReplaceQuotesWithEscapedQuotes();

	TArray<FString> SubmitParameters;
	SubmitParameters.Add(TEXT("sync"));
	SubmitParameters.Add(FString::Printf(TEXT("--message=\"%s\""), *EscapedMessage));

	const FString SubmitCommand = FString::Join(SubmitParameters, TEXT(" "));

	FCliParametersV2 Parameters = {SubmitCommand};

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

TValueOrError<FAnchorpointHistory, FString> AnchorpointCliOperationsV2::GetHistoryInfo(const FString& InFile)
{
	const FString RelativePath = AnchorpointCliOperations::ConvertFullPathToApInternal(InFile);

	TArray<FString> HistoryParameters;
	HistoryParameters.Add(TEXT("history log --count=100"));
	HistoryParameters.Add(FString::Printf(TEXT("\"%s\""), *RelativePath));

	const FString HistoryCommand = FString::Join(HistoryParameters, TEXT(" "));

	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommandV2(HistoryCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	// Example output: {"commits":[{"id":"a68dbe41...","author":"John Doe","author_email":"john@doe.com","timestamp":1789654835,"subject":"Update the hero",...}]}
	TSharedPtr<FJsonObject> Object = ProcessOutput.OutputAsJsonObject();
	if (!Object.IsValid() || !Object->HasTypedField<EJson::Array>(TEXT("commits")))
	{
		return MakeError(TEXT("Failed to parse output to JSON."));
	}

	FAnchorpointHistory History;
	for (const TSharedPtr<FJsonValue>& Commit : Object->GetArrayField(TEXT("commits")))
	{
		const TSharedPtr<FJsonObject> CommitObject = Commit->AsObject();
		if (!CommitObject.IsValid())
		{
			continue;
		}

		FAnchorpointHistoryEntry Entry;
		CommitObject->TryGetStringField(TEXT("id"), Entry.Commit);
		CommitObject->TryGetStringField(TEXT("author"), Entry.Author);
		CommitObject->TryGetStringField(TEXT("subject"), Entry.Message);

		int64 Timestamp = 0; CommitObject->TryGetNumberField(TEXT("timestamp"), Timestamp);
		Entry.Date = FDateTime::FromUnixTimestamp(Timestamp);

		History.Add(Entry);
	}

	return MakeValue(History);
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
			Result.Add(AnchorpointCliOperations::ConvertApInternalToFull(FromPath), EAnchorpointFileOperation::Deleted);
			Result.Add(AnchorpointCliOperations::ConvertApInternalToFull(Path), EAnchorpointFileOperation::Added);
			continue;
		}

		Result.Add(AnchorpointCliOperations::ConvertApInternalToFull(Path), Operation);
	}

	return MakeValue(Result);
}
