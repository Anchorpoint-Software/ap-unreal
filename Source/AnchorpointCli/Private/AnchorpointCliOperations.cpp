// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#include "AnchorpointCliOperations.h"

#include <Misc/FileHelper.h>
#include <Dom/JsonObject.h>
#include <Dom/JsonValue.h>
#include <Framework/Notifications/NotificationManager.h>
#include <Widgets/Notifications/SNotificationList.h>
#include <ISourceControlModule.h>
#include <ISourceControlProvider.h>
#include <SourceControlOperations.h>

#include "AnchorpointCli.h"
#include "AnchorpointCliConnectSubsystem.h"
#include "AnchorpointCliLog.h"
#include "AnchorpointCliCommands.h"
#include "AnchorpointCliProcess.h"
#include "AnchorpointCliOperationsV2.h"

bool AnchorpointCliOperations::IsInstalled()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::IsInstalled);

	const FAnchorpointCliModule& CliModule = FAnchorpointCliModule::Get();
	const FString CliPath = CliModule.IsCliV2() ? CliModule.GetCliV2Path() : CliModule.GetCliPath();
	return !CliPath.IsEmpty() && FPaths::FileExists(CliPath);
}

void AnchorpointCliOperations::ShowInAnchorpoint(FString InPath)
{
	if (InPath.IsEmpty())
	{
		const FString ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
		InPath = ProjectDir;
	}

	const FString ApplicationPath = FAnchorpointCliModule::Get().GetApplicationPath();
	const FString ApplicationArgs = FAnchorpointCliModule::Get().IsCliV2() ? FString::Printf(TEXT("--open \"%s\""), *InPath) : FString::Printf(TEXT("\"%s\""), *InPath);
	FPlatformProcess::CreateProc(*ApplicationPath, *ApplicationArgs, true, true, false, nullptr, 0, nullptr, nullptr);
}

FString AnchorpointCliOperations::GetRepositoryRootPath()
{
	static FString RepositoryRootPath;
	if (!RepositoryRootPath.IsEmpty())
	{
		return RepositoryRootPath;
	}

	static FCriticalSection RepositoryRootMutex;
	FScopeLock RepositoryRootUpdateLock(&RepositoryRootMutex);

	// Searching for the .approject file (or the .git folder for the CLI V2) in the project directory and all its parent directories
	FString SearchPath = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	const FString RootPattern = FAnchorpointCliModule::Get().IsCliV2() ? TEXT(".git") : TEXT("*.approj");

	while (!SearchPath.IsEmpty())
	{
		TArray<FString> AnchorpointProjectFile;
		IFileManager::Get().FindFiles(AnchorpointProjectFile, *(SearchPath / RootPattern), true, true);

		if (!AnchorpointProjectFile.IsEmpty())
		{
			RepositoryRootPath = SearchPath;
			if (!RepositoryRootPath.EndsWith("/"))
			{
				RepositoryRootPath += "/";
			}

			return RepositoryRootPath;
		}

		SearchPath = FPaths::GetPath(SearchPath);
	}

	return {};
}

bool AnchorpointCliOperations::IsUnderRepositoryPath(const FString& InPath)
{
	FString RootFolder = GetRepositoryRootPath();
	return FPaths::IsUnderDirectory(InPath, RootFolder);
}

FString AnchorpointCliOperations::ConvertFullPathToApInternal(const FString& InFullPath)
{
	FString Path = InFullPath;
	FPaths::CollapseRelativeDirectories(Path);

	const FString RootFolder = GetRepositoryRootPath();
	Path = Path.Replace(*RootFolder, TEXT(""), ESearchCase::CaseSensitive);

	return Path;
}

FString AnchorpointCliOperations::ConvertApInternalToFull(const FString& InRelativePath)
{
	FString Path = GetRepositoryRootPath() / InRelativePath;
	FPaths::NormalizeDirectoryName(Path);

	return Path;
}

FString AnchorpointCliOperations::ConvertFullPathToProjectRelative(const FString& InPath)
{
	FString Result = InPath;
	FPaths::MakePathRelativeTo(Result, *FPaths::ProjectDir());
	return Result;
}

TValueOrError<FAnchorpointVersion, FString> AnchorpointCliOperations::GetCliVersion()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::GetCliVersion);

	static TOptional<FAnchorpointVersion> CachedValue;
	if (CachedValue.IsSet())
	{
		return MakeValue(*CachedValue);
	}

	FString InfoCommand = TEXT("info");

	FCliResult ProcessOutput;
	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		FString VersionCommand = TEXT("--version");
		ProcessOutput = AnchorpointCliCommands::RunApCommandV2(VersionCommand);
	}
	else
	{
		ProcessOutput = AnchorpointCliCommands::RunApCommand(InfoCommand);
	}

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	TSharedPtr<FJsonObject> Info = ProcessOutput.OutputAsJsonObject();
	if (!Info || !Info->HasField(TEXT("version")))
	{
		return MakeError(TEXT("Info command output is missing version field"));
	}

	FString RawVersion = Info->GetStringField(TEXT("version"));

	FRegexPattern Pattern(TEXT("(\\d+)\\.(\\d+)\\.(\\d+)"));
	FRegexMatcher Matcher(Pattern, RawVersion);

	if (!Matcher.FindNext())
	{
		const FString ParseFailure = FString::Printf(TEXT("Failed to parse version from %s"), *RawVersion);
		return MakeError(ParseFailure);
	}

	const int32 Major = FCString::Atoi(*Matcher.GetCaptureGroup(1));
	const int32 Minor = FCString::Atoi(*Matcher.GetCaptureGroup(2));
	const int32 Patch = FCString::Atoi(*Matcher.GetCaptureGroup(3));

	static FCriticalSection CliVersionMutex;
	FScopeLock CliVersionUpdateLock(&CliVersionMutex);

	CachedValue = FAnchorpointVersion(Major, Minor, Patch);

	return MakeValue(*CachedValue);
}

TValueOrError<bool, FString> AnchorpointCliOperations::IsLoggedIn(bool bSkipCache)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::IsLoggedIn);

	static TOptional<bool> bCachedValue;
	if (bCachedValue.IsSet() && !bSkipCache)
	{
		return MakeValue(*bCachedValue);
	}

	bool bIsLoggedIn = false;
	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		TValueOrError<bool, FString> LoggedInResult = AnchorpointCliOperationsV2::IsLoggedIn();
		if (LoggedInResult.HasError())
		{
			return MakeError(LoggedInResult.StealError());
		}

		bIsLoggedIn = LoggedInResult.GetValue();
	}
	else
	{
		FString InfoCommand = TEXT("info");
		FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommand(InfoCommand);
		if (!ProcessOutput.DidSucceed())
		{
			return MakeError(ProcessOutput.GetBestError());
		}

		TSharedPtr<FJsonObject> Info = ProcessOutput.OutputAsJsonObject();
		if (!Info || !Info->HasField(TEXT("authenticated")))
		{
			return MakeError(TEXT("Info command output is missing authenticated field"));
		}

		bIsLoggedIn = Info->GetBoolField(TEXT("authenticated"));
	}

	static FCriticalSection LoggedInMutex;
	FScopeLock LoggedInUpdateLock(&LoggedInMutex);

	bCachedValue = bIsLoggedIn;
	return MakeValue(*bCachedValue);
}

TValueOrError<FString, FString> AnchorpointCliOperations::GetCurrentUser()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::GetCurrentUser);

	static FString CurrentUser;
	if (!CurrentUser.IsEmpty())
	{
		// Return the cached value if we have run this before
		return MakeValue(CurrentUser);
	}

	static FCriticalSection CurrentUserMutex;
	FScopeLock CurrentUserUpdateLock(&CurrentUserMutex);

	if (!CurrentUser.IsEmpty())
	{
		// There is a chance it was resolved by the time we acquired the mutex
		return MakeValue(CurrentUser);
	}

	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		TValueOrError<FString, FString> CurrentUserResult = AnchorpointCliOperationsV2::GetCurrentUser();
		if (CurrentUserResult.HasError())
		{
			return MakeError(CurrentUserResult.StealError());
		}

		CurrentUser = CurrentUserResult.GetValue();
	}
	else
	{
		FString UserCommand = TEXT("user list");
		FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommand(UserCommand);
		if (!ProcessOutput.DidSucceed())
		{
			return MakeError(ProcessOutput.GetBestError());
		}

		TArray<TSharedPtr<FJsonValue>> Users = ProcessOutput.OutputAsJsonArray();
		for (const TSharedPtr<FJsonValue>& User : Users)
		{
			TSharedPtr<FJsonObject> UserObject = User->AsObject();
			if (UserObject->HasField(TEXT("current")) && UserObject->GetBoolField(TEXT("current")))
			{
				CurrentUser = UserObject->GetStringField(TEXT("email"));
				break;
			}
		}
	}

	if (CurrentUser.IsEmpty())
	{
		return MakeError(TEXT("Could not find current user"));
	}

	UE_LOG(LogAnchorpointCli, Log, TEXT("Current user found: %s"), *CurrentUser);
	return MakeValue(CurrentUser);
}

TValueOrError<FString, FString> AnchorpointCliOperations::GetUserDisplayName(const FString& InUserEmail)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::GetUserDisplayName);

	static TMap<FString, FString> CachedUsers;
	if (FString* CachedDisplayName = CachedUsers.Find(InUserEmail))
	{
		return MakeValue(*CachedDisplayName);
	}

	static FCriticalSection CachedUsersMutex;
	FScopeLock CachedUsersUpdateLock(&CachedUsersMutex);

	if (FString* CachedDisplayName = CachedUsers.Find(InUserEmail))
	{
		// There is a chance it was resolved by the time we acquired the mutex
		return MakeValue(*CachedDisplayName);
	}

	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		TValueOrError<TMap<FString, FString>, FString> UsersResult = AnchorpointCliOperationsV2::GetUsers();
		if (UsersResult.HasError())
		{
			return MakeError(UsersResult.StealError());
		}

		CachedUsers = UsersResult.StealValue();
	}
	else
	{
		FString UserCommand = TEXT("user list");
		FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommand(UserCommand);
		if (!ProcessOutput.DidSucceed())
		{
			return MakeError(ProcessOutput.GetBestError());
		}

		TArray<TSharedPtr<FJsonValue>> Users = ProcessOutput.OutputAsJsonArray();
		CachedUsers.Empty();

		for (const TSharedPtr<FJsonValue> User : Users)
		{
			TSharedPtr<FJsonObject> UserObject = User->AsObject();

			const FString Email = UserObject->GetStringField(TEXT("email"));
			const FString Name = UserObject->GetStringField(TEXT("name"));

			CachedUsers.Add(Email, Name);
		}
	}

	if (FString* CachedDisplayName = CachedUsers.Find(InUserEmail))
	{
		return MakeValue(*CachedDisplayName);
	}

	return MakeError(TEXT("User not found"));
}

TValueOrError<FAnchorpointStatus, FString> AnchorpointCliOperations::GetStatus(const TArray<FString>& InFiles, bool bForced)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::GetStatus);

	UAnchorpointCliConnectSubsystemBase* ConnectSubsystem = GEditor->GetEditorSubsystem<UAnchorpointCliConnectSubsystemBase>();
	TOptional<FAnchorpointStatus> CachedStatus = ConnectSubsystem ? ConnectSubsystem->GetCachedStatus() : TOptional<FAnchorpointStatus>();

	// Any non-forced status update can access the cached status for a faster response if available (even if an update is in progress)
	if (!bForced && CachedStatus.IsSet())
	{
		return MakeValue(CachedStatus.GetValue());
	}

	// NOTE: Lock is needed to prevent multiple threads from updating the status at the same time
	static FCriticalSection StatusUpdateLock;
	FScopeLock ScopeLock(&StatusUpdateLock);

	CachedStatus = ConnectSubsystem ? ConnectSubsystem->GetCachedStatus() : TOptional<FAnchorpointStatus>();
	if (!bForced && CachedStatus.IsSet())
	{
		//NOTE: After the lock was acquired, the status may have changed, so it's worth checking again
		return MakeValue(CachedStatus.GetValue());
	}

	FAnchorpointStatus Status;
	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		TValueOrError<FAnchorpointStatus, FString> StatusResult = AnchorpointCliOperationsV2::GetStatus(InFiles);
		if (StatusResult.HasError())
		{
			return MakeError(StatusResult.StealError());
		}

		Status = StatusResult.StealValue();
	}
	else
	{
		TArray<FString> StatusParams;
		StatusParams.Add(TEXT("status"));

		if (!InFiles.IsEmpty())
		{
			StatusParams.Add(TEXT("--paths"));
			for (const FString& File : InFiles)
			{
				if (AnchorpointCliOperations::IsUnderRepositoryPath(File))
				{
					StatusParams.Add(FString::Printf(TEXT("\"%s\""), *AnchorpointCliOperations::ConvertFullPathToApInternal(File)));
				}
			}
		}

		FString StatusCommand = FString::Join(StatusParams, TEXT(" "));
		FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommand(StatusCommand);
		if (!ProcessOutput.DidSucceed())
		{
			return MakeError(ProcessOutput.GetBestError());
		}

		TSharedPtr<FJsonObject> Object = ProcessOutput.OutputAsJsonObject();
		if (!Object.IsValid())
		{
			return MakeError(FString::Printf(TEXT("Failed to parse output to JSON.")));
		}

		FString Error;
		if (Object->TryGetStringField(TEXT("error"), Error))
		{
			return MakeError(FString::Printf(TEXT("CLI error: %s"), *Error));
		}

		Status = FAnchorpointStatus::FromJson(Object.ToSharedRef());
	}

	if (InFiles.IsEmpty())
	{
		if (ConnectSubsystem)
		{
			// Only a project-wide (no specific files provided) status update should be cached
			ConnectSubsystem->UpdateStatusCacheIfPossible(Status);
		}
	}

	return MakeValue(Status);
}

TValueOrError<FAnchorpointLocks, FString> AnchorpointCliOperations::GetLockedFiles()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::GetLockedFiles);

	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::GetLockedFiles({});
	}

	FString ListCommand = TEXT("lock list");
	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommand(ListCommand);
	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	//NOTE: The parsing here is a bit different because we get: `["file": "user"]` (array of key -> value) as output
	// compared to `ap status` which returns `{ locked_files: {"file": "user"} }` (nested object with key -> value)

	FAnchorpointLocks Locks;
	for (const TSharedPtr<FJsonValue>& Lock : ProcessOutput.OutputAsJsonArray())
	{
		TSharedPtr<FJsonObject> LockObject = Lock->AsObject();
		for (const TTuple<FString, TSharedPtr<FJsonValue>>& LockedFile : LockObject->Values)
		{
			Locks.Add(ConvertApInternalToFull(LockedFile.Key), LockedFile.Value->AsString());
		}
	}

	return MakeValue(Locks);
}

TValueOrError<FAnchorpointOutdated, FString> AnchorpointCliOperations::GetOutdatedFiles()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::GetOutdatedFiles);

	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::GetOutdatedFiles();
	}

	FString StatusCommand = TEXT("status --outdated");
	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommand(StatusCommand);
	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	TSharedPtr<FJsonObject> Object = ProcessOutput.OutputAsJsonObject();
	if (!Object.IsValid())
	{
		return MakeError(FString::Printf(TEXT("Failed to parse output to JSON.")));
	}

	FString Error;
	if (Object->TryGetStringField(TEXT("error"), Error))
	{
		return MakeError(FString::Printf(TEXT("CLI error: %s"), *Error));
	}

	FAnchorpointStatus Status = FAnchorpointStatus::FromJson(Object.ToSharedRef());
	return MakeValue(Status.Outdated);
}

TValueOrError<FString, FString> AnchorpointCliOperations::DisableAutoLock()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::DisableAutoLock);

	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		// Note: The CLI V2 has no auto-lock setting to disable
		return MakeValue(TEXT("Success"));
	}

	// Note: Running `config set --key key --value value` is not directly supported, but this is the format the unreal the ini parser expects
	// Alternatively, (1) we could run the command directly skipping the ini file or (2) implement key-value pairs in the parser
	FString AutoLockSetCommand = FString::Printf(TEXT("config set --key git-auto-lock --value false"));

	FCliResult AutoLockSetOutput = AnchorpointCliCommands::RunApCommand(AutoLockSetCommand);

	if (!AutoLockSetOutput.DidSucceed())
	{
		return MakeError(AutoLockSetOutput.GetBestError());
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FString, FString> AnchorpointCliOperations::LockFiles(const TArray<FString>& InFiles)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::LockFiles);

	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::LockFiles(InFiles);
	}

	TArray<FString> LockParams;
	LockParams.Add(TEXT("lock create"));
	LockParams.Add(TEXT("--git"));
	LockParams.Add(TEXT("--keep"));
	LockParams.Add(TEXT("--files"));

	for (const FString& File : InFiles)
	{
		if (!AnchorpointCliOperations::IsUnderRepositoryPath(File))
		{
			return MakeError(FString::Printf(TEXT("Cannot lock file outside the Anchorpoint project: %s"), *File));
		}

		LockParams.Add(FString::Printf(TEXT("\"%s\""), *AnchorpointCliOperations::ConvertFullPathToApInternal(File)));
	}

	FString LockCommand = FString::Join(LockParams, TEXT(" "));
	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommand(LockCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FString, FString> AnchorpointCliOperations::UnlockFiles(const TArray<FString>& InFiles, bool bInReleaseWithChanges)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::UnlockFiles);

	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::UnlockFiles(InFiles, bInReleaseWithChanges);
	}

	TArray<FString> UnlockParams;
	UnlockParams.Add(TEXT("lock remove"));
	UnlockParams.Add(TEXT("--files"));

	for (const FString& File : InFiles)
	{
		UnlockParams.Add(FString::Printf(TEXT("\"%s\""), *AnchorpointCliOperations::ConvertFullPathToApInternal(File)));
	}

	FString UnlockCommand = FString::Join(UnlockParams, TEXT(" "));
	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommand(UnlockCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FString, FString> AnchorpointCliOperations::Revert(const TArray<FString>& InFiles)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::Revert);

	if (InFiles.IsEmpty())
	{
		return MakeValue(TEXT("No files to revert"));
	}

	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::Revert(InFiles);
	}

	TArray<FString> RevertParams;
	RevertParams.Add(TEXT("revert"));
	RevertParams.Add(TEXT("--files"));

	for (const FString& File : InFiles)
	{
		RevertParams.Add(FString::Printf(TEXT("\"%s\""), *AnchorpointCliOperations::ConvertFullPathToApInternal(File)));
	}

	FString RevertCommand = FString::Join(RevertParams, TEXT(" "));
	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommand(RevertCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FString, FString> AnchorpointCliOperations::DeleteFiles(const TArray<FString>& InFiles)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::DeleteFiles);

	for (const FString& File : InFiles)
	{
		IFileManager::Get().Delete(*File, false, true, true);
	}

	return MakeValue(TEXT("Success"));
}

bool IsSubmitFinished(const TSharedRef<FAnchorpointCliProcess>& InProcess, const FString& InProcessOutput)
{
	if (InProcessOutput.Contains(TEXT("Uploading LFS objects"))
		|| InProcessOutput.Contains(TEXT("Pushing Git Changes"))
		|| InProcessOutput.Contains(TEXT("Uploading Files")))
	{
		UE_LOG(LogAnchorpointCli, Verbose, TEXT("Special log messages found. Marking submit as finished early."));

		const FText ProgressText = NSLOCTEXT("Anchorpoint", "CheckInSuccess", "Background push started");
		const FText FinishText = NSLOCTEXT("Anchorpoint", "CheckInFinish", "Background push completed");
		AnchorpointCliOperations::MonitorProcessWithNotification(InProcess, ProgressText, FinishText);

		// Note: In case we detach the process early, we will queue a status update at the end of the push.
		// This is particularly important when the CLI is not connected because we won't receive any status updates.
		InProcess->OnProcessEnded.AddLambda([]()
		{
			AsyncTask(ENamedThreads::GameThread,
			          []
			          {
				          ISourceControlModule::Get().GetProvider().Execute(ISourceControlOperation::Create<FUpdateStatus>(), {}, EConcurrency::Asynchronous);
			          });
		});

		return true;
	}

	return false;
}

TValueOrError<FString, FString> AnchorpointCliOperations::SubmitFiles(TArray<FString> InFiles, const FString& InMessage, bool bInKeepCheckedOut)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::SubmitFiles);

	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::SubmitFiles(InFiles, InMessage, bInKeepCheckedOut);
	}

	TArray<FString> SubmitParams;
	SubmitParams.Add(TEXT("sync"));
	SubmitParams.Add(TEXT("--noProjectSaved"));
	SubmitParams.Add(TEXT("--files"));

	for (const FString& File : InFiles)
	{
		SubmitParams.Add(FString::Printf(TEXT("\"%s\""), *AnchorpointCliOperations::ConvertFullPathToApInternal(File)));
	}

	FString EscapedMessage = InMessage;
	EscapedMessage.ReplaceInline(TEXT("\r\n"), TEXT(R"(\\\r\\\n)"));
	SubmitParams.Add(FString::Printf(TEXT("--message \"%s\""), *EscapedMessage));

	FString SubmitCommand = FString::Join(SubmitParams, TEXT(" "));

	FCliParameters Parameters = {SubmitCommand};
	Parameters.OnProcessUpdate = IsSubmitFinished;

	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommand(Parameters);

	// NOTE: for the submit command, we can't rely on the DidSucceed() as the process will be deatched while LFS uploads,
	// Therefore no exit code will be available so we will check the output for errors instead.
	const FString PotentialError = ProcessOutput.GetBestError();
	if (!PotentialError.IsEmpty())
	{
		return MakeError(PotentialError);
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FAnchorpointHistory, FString> AnchorpointCliOperations::GetHistoryInfo(const FString& InFile)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(AnchorpointCliOperations::GetHistoryInfo);

	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::GetHistoryInfo(InFile);
	}

	TArray<FString> HistoryParams;
	HistoryParams.Add(TEXT("log"));
	HistoryParams.Add(TEXT("--file"));
	HistoryParams.Add(AnchorpointCliOperations::ConvertFullPathToApInternal(InFile));
	HistoryParams.Add(TEXT("--n"));
	HistoryParams.Add(TEXT("100")); //TODO: Talk to Jochen to remove this hardcoded thing and just get all the history

	FString HistoryCommand = FString::Join(HistoryParams, TEXT(" "));

	FCliResult ProcessOutput = AnchorpointCliCommands::RunApCommand(HistoryCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	TArray<TSharedPtr<FJsonValue>> HistoryEntries = ProcessOutput.OutputAsJsonArray();
	TArray<FAnchorpointHistoryEntry> History = FAnchorpointHistoryEntry::ArrayFromJsonArray(HistoryEntries);

	return MakeValue(History);
}

TValueOrError<FAnchorpointConflictStatus, FString> AnchorpointCliOperations::GetConflictStatus(const FString& InFile)
{
	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::GetConflictStatus(InFile);
	}

	TArray<FString> ConflictParams;
	ConflictParams.Add(TEXT("ls-files"));
	ConflictParams.Add(TEXT("--unmerged"));

	//Note: This will run as a git command so we need project relative paths 
	ConflictParams.Add(ConvertFullPathToProjectRelative(InFile));

	const FString ConflictCommand = FString::Join(ConflictParams, TEXT(" "));

	FCliResult ProcessOutput = AnchorpointCliCommands::RunGitCommand(ConflictCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	TArray<FString> OutputLines;
	ProcessOutput.OutputString.ParseIntoArrayLines(OutputLines);

	if (OutputLines.Num() != 3)
	{
		// Not output reported means no conflict
		FAnchorpointConflictStatus Result = {};
		return MakeValue(Result);
	}

	FAnchorpointConflictStatus Result = {OutputLines};
	Result.RemoteFilename = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / Result.RemoteFilename);
	Result.CommonAncestorFilename = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / Result.CommonAncestorFilename);

	return MakeValue(Result);
}


TValueOrError<FString, FString> AnchorpointCliOperations::DownloadFileViaCommitId(const FString& InCommitId, const FString& InFile, const FString& Destination)
{
	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::DownloadFileViaCommitId(InCommitId, InFile, Destination);
	}

	TArray<FString> RevisionParserParameters;
	RevisionParserParameters.Add(TEXT("rev-parse"));
	RevisionParserParameters.Add(FString::Printf(TEXT("%s:%s"), *InCommitId, *ConvertFullPathToApInternal(InFile)));

	const FString RevisionParserCommand = FString::Join(RevisionParserParameters, TEXT(" "));

	FCliResult ProcessOutput = AnchorpointCliCommands::RunGitCommand(RevisionParserCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	const FString OID = ProcessOutput.OutputString;
	if (OID.IsEmpty())
	{
		return MakeError(TEXT("No OID received"));
	}

	return DownloadFileViaOID(OID, InFile, Destination);
}

TValueOrError<FString, FString> AnchorpointCliOperations::DownloadFileViaOID(const FString& InOID, const FString& InFile, const FString& Destination)
{
	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::DownloadFileViaOID(InOID, InFile, Destination);
	}

	TArray<FString> DownloadParameters;
	DownloadParameters.Add(TEXT("cat-file"));
	DownloadParameters.Add(FString::Printf(TEXT("--filters %s"), *InOID));
	DownloadParameters.Add(FString::Printf(TEXT("--path %s"), *ConvertFullPathToApInternal(InFile)));

	const FString DownloadCommand = FString::Join(DownloadParameters, TEXT(" "));

	FCliResult ProcessOutput = AnchorpointCliCommands::RunGitCommand(DownloadCommand, true);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	TArray<uint8> BinaryResult = ProcessOutput.OutputBinary;
	if (BinaryResult.IsEmpty())
	{
		return MakeError(TEXT("No data received"));
	}

	const bool bWriteSuccess = FFileHelper::SaveArrayToFile(BinaryResult, *Destination);
	if (!bWriteSuccess)
	{
		return MakeError(FString::Printf(TEXT("Failed to write file to %s"), *Destination));
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FString, FString> AnchorpointCliOperations::MarkConflictSolved(const TArray<FString>& InFiles)
{
	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::MarkConflictSolved(InFiles);
	}

	FString ResolveCommand = TEXT("add");

	for (const FString& File : InFiles)
	{
		//Note: This will run as a git command so we need project relative paths 
		ResolveCommand.Appendf(TEXT(" '%s'"), *ConvertFullPathToProjectRelative(File));
	}

	FCliResult ProcessOutput = AnchorpointCliCommands::RunGitCommand(ResolveCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	return MakeValue(TEXT("Success"));
}

TValueOrError<FString, FString> AnchorpointCliOperations::GetCurrentCommitId()
{
	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::GetCurrentCommitId();
	}

	FCliResult ProcessOutput = AnchorpointCliCommands::RunGitCommand(TEXT("rev-parse HEAD"));

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	const FString CommitId = ProcessOutput.OutputString.TrimStartAndEnd();
	if (CommitId.IsEmpty())
	{
		return MakeError(TEXT("No commit id received"));
	}

	return MakeValue(CommitId);
}

TValueOrError<int32, FString> AnchorpointCliOperations::CompareCommits(const FString& InCommitId, const FString& InOtherCommitId)
{
	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::CompareCommits(InCommitId, InOtherCommitId);
	}

	TArray<FString> CompareParameters;
	CompareParameters.Add(TEXT("rev-list"));
	CompareParameters.Add(TEXT("--left-right"));
	CompareParameters.Add(TEXT("--count"));
	CompareParameters.Add(FString::Printf(TEXT("%s...%s"), *InCommitId, *InOtherCommitId));

	const FString CompareCommand = FString::Join(CompareParameters, TEXT(" "));

	FCliResult ProcessOutput = AnchorpointCliCommands::RunGitCommand(CompareCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	// Example output: "0\t3" (commits only in the first history and commits only in the other one)
	const FString CommitCounts = ProcessOutput.OutputString.TrimStartAndEnd();

	FString OnlyInCommit;
	FString OnlyInOtherCommit;
	if (!CommitCounts.Split(TEXT("\t"), &OnlyInCommit, &OnlyInOtherCommit))
	{
		return MakeError(TEXT("Invalid commit counts received"));
	}

	const int32 OnlyInCommitCount = FCString::Atoi(*OnlyInCommit);
	const int32 OnlyInOtherCommitCount = FCString::Atoi(*OnlyInOtherCommit);

	if (OnlyInCommitCount > 0 && OnlyInOtherCommitCount > 0)
	{
		return MakeError(FString::Printf(TEXT("Commits '%s' and '%s' are on diverging histories and cannot be ordered"), *InCommitId, *InOtherCommitId));
	}

	if (OnlyInOtherCommitCount > 0)
	{
		return MakeValue(-1);
	}

	if (OnlyInCommitCount > 0)
	{
		return MakeValue(1);
	}

	return MakeValue(0);
}

TValueOrError<FAnchorpointFileStates, FString> AnchorpointCliOperations::GetChangedFiles(const FString& InBaseCommitId, const FString& InTargetCommitId, const TArray<FString>& InFiles)
{
	if (FAnchorpointCliModule::Get().IsCliV2())
	{
		return AnchorpointCliOperationsV2::GetChangedFiles(InBaseCommitId, InTargetCommitId, InFiles);
	}

	TArray<FString> DiffParameters;
	DiffParameters.Add(TEXT("diff"));
	DiffParameters.Add(TEXT("--name-status"));
	DiffParameters.Add(TEXT("--no-renames"));
	DiffParameters.Add(InBaseCommitId);
	DiffParameters.Add(InTargetCommitId);
	DiffParameters.Add(TEXT("--"));

	for (const FString& File : InFiles)
	{
		//Note: This will run as a git command so we need project relative paths
		DiffParameters.Add(FString::Printf(TEXT("'%s'"), *ConvertFullPathToProjectRelative(File)));
	}

	const FString DiffCommand = FString::Join(DiffParameters, TEXT(" "));

	FCliResult ProcessOutput = AnchorpointCliCommands::RunGitCommand(DiffCommand);

	if (!ProcessOutput.DidSucceed())
	{
		return MakeError(ProcessOutput.GetBestError());
	}

	TArray<FString> OutputLines;
	ProcessOutput.OutputString.ParseIntoArrayLines(OutputLines);

	// Example output: "M\tGame/Content/Maps/Main.umap"
	FAnchorpointFileStates Result;
	for (const FString& Line : OutputLines)
	{
		FString Action;
		FString File;
		if (Line.Split(TEXT("\t"), &Action, &File))
		{
			Result.Add(ConvertApInternalToFull(File), LexFromString(Action));
		}
	}

	return MakeValue(Result);
}

void AnchorpointCliOperations::MonitorProcessWithNotification(const TSharedRef<FAnchorpointCliProcess>& Process, const FText& ProgressText, const FText& FinishText)
{
	struct FMonitorProcessNotification
	{
		FString Message;
		int Progress;
	};

	TSharedPtr<FMonitorProcessNotification> NotificationData = MakeShared<FMonitorProcessNotification>();
	NotificationData->Message = ProgressText.ToString();
	NotificationData->Progress = 0;

	AsyncTask(ENamedThreads::GameThread,
	          [=]()
	          {
		          FProgressNotificationHandle NotificationHandle = FSlateNotificationManager::Get().StartProgressNotification(ProgressText, 100);

		          // This process will be monitored in the background, so whatever was in the output doesn't matter anymore.
		          // So in order to simplify the parsing of the output, we clear it.
		          Process->ClearStdErrData();

		          Process->OnProcessUpdated.AddLambda([Process, NotificationData]()
		          {
			          FString StdErrString;
			          TArray<uint8> StdErrBinary;
			          Process->GetStdErrData(StdErrString, StdErrBinary);
			          Process->ClearStdErrData();

			          TSharedPtr<FJsonObject> JsonObject;
			          TSharedRef<TJsonReader<>> JsonReader = TJsonReaderFactory<>::Create(StdErrString);
			          if (!FJsonSerializer::Deserialize(JsonReader, JsonObject) || !JsonObject.IsValid())
			          {
				          return;
			          }

			          FString ProgressText;
			          JsonObject->TryGetStringField(TEXT("progress-text"), ProgressText);

			          int ProgressValue = 0;
			          JsonObject->TryGetNumberField(TEXT("progress-value"), ProgressValue);

			          NotificationData->Message = ProgressText;
			          NotificationData->Progress = ProgressValue;
		          });

		          FDelegateHandle PostTickHandle = FSlateApplication::Get().OnPostTick().AddLambda([NotificationHandle, NotificationData](float DeltaTime)
		          {
			          FSlateNotificationManager::Get().UpdateProgressNotification(NotificationHandle, NotificationData->Progress, 0, FText::FromString(NotificationData->Message));
		          });

		          Process->OnProcessEnded.AddLambda([NotificationHandle, PostTickHandle, FinishText]()
		          {
			          AsyncTask(ENamedThreads::GameThread,
			                    [NotificationHandle, PostTickHandle, FinishText]()
			                    {
				                    FSlateApplication::Get().OnPostTick().Remove(PostTickHandle);

				                    FSlateNotificationManager::Get().CancelProgressNotification(NotificationHandle);

				                    FNotificationInfo* Info = new FNotificationInfo(FinishText);
				                    Info->ExpireDuration = 5.0f;
				                    Info->Image = FAppStyle::Get().GetBrush("Icons.SuccessWithColor.Large");
				                    FSlateNotificationManager::Get().QueueNotification(Info);
			                    });
		          });
	          });
}

FAnchorpointVersion::FAnchorpointVersion(int InMajor, int InMinor, int InPatch)
{
	MajorVersion = InMajor;
	MinorVersion = InMinor;
	PatchVersion = InPatch;
}

bool FAnchorpointVersion::IsCurrent(int InMajor, int InMinor, int InPatch) const
{
	return InMajor == MajorVersion && InMinor == MinorVersion && InPatch == PatchVersion;
}

bool FAnchorpointVersion::IsAfter(int InMajor, int InMinor, int InPatch) const
{
	if (IsDev())
	{
		//NOTE: We consider any dev version to be the latest possible, therefore after any version.
		return true;
	}

	if (MajorVersion != InMajor)
	{
		return MajorVersion > InMajor;
	}

	if (MinorVersion != InMinor)
	{
		return MinorVersion > InMinor;
	}

	return PatchVersion > InPatch;
}

bool FAnchorpointVersion::IsAfterOrCurrent(int InMajor, int InMinor, int InPatch) const
{
	return IsAfter(InMajor, InMinor, InPatch) || IsCurrent(InMajor, InMinor, InPatch);
}

bool FAnchorpointVersion::IsBefore(int InMajor, int InMinor, int InPatch) const
{
	return !IsAfterOrCurrent(InMajor, InMinor, InPatch);
}

bool FAnchorpointVersion::IsBeforeOrCurrent(int InMajor, int InMinor, int InPatch) const
{
	return IsBefore(InMajor, InMinor, InPatch) || IsCurrent(InMajor, InMinor, InPatch);
}

bool FAnchorpointVersion::IsDev() const
{
	return MajorVersion == 0 && MinorVersion == 9 && PatchVersion == 0;
}