// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#pragma once

#include "AnchorpointCliOperations.h"

class FJsonObject;
class FJsonValue;

namespace JsonHelpers
{
	bool GetBoolField(const TSharedPtr<FJsonObject>& InObject, FStringView InField);
	int64 GetInt64Field(const TSharedPtr<FJsonObject>& InObject, FStringView InField);
	FString GetStringField(const TSharedPtr<FJsonObject>& InObject, FStringView InField);
	const TArray<TSharedPtr<FJsonValue>>& GetArrayField(const TSharedPtr<FJsonObject>& InObject, FStringView InField);
}

namespace AnchorpointCliOperationsV2
{
	TValueOrError<bool, FString> IsLoggedIn();
	TValueOrError<FString, FString> GetCurrentUser();
	TValueOrError<TMap<FString, FString>, FString> GetUsers();

	TValueOrError<FAnchorpointStatus, FString> GetStatus(const TArray<FString>& InFiles);
	TValueOrError<FAnchorpointLocks, FString> GetLockedFiles(const TArray<FString>& InFiles);
	TValueOrError<FAnchorpointOutdated, FString> GetOutdatedFiles();
	TValueOrError<FString, FString> LockFiles(const TArray<FString>& InFiles);
	TValueOrError<FString, FString> UnlockFiles(const TArray<FString>& InFiles, bool bInReleaseWithChanges);
	TValueOrError<FString, FString> Revert(const TArray<FString>& InFiles);
	TValueOrError<FString, FString> SubmitFiles(const TArray<FString>& InFiles, const FString& InMessage, bool bInKeepCheckedOut);

	TValueOrError<FAnchorpointConflictStatus, FString> GetConflictStatus(const FString& InFile);
	TValueOrError<FAnchorpointHistory, FString> GetHistoryInfo(const FString& InFile);
	TValueOrError<FString, FString> DownloadFileViaCommitId(const FString& InCommitId, const FString& InFile, const FString& Destination);
	TValueOrError<FString, FString> DownloadFileViaOID(const FString& InOID, const FString& InFile, const FString& Destination);
	TValueOrError<FString, FString> MarkConflictSolved(const TArray<FString>& InFiles);

	TValueOrError<FString, FString> GetCurrentCommitId();
	TValueOrError<int32, FString> CompareCommits(const FString& InCommitId, const FString& InOtherCommitId);
	TValueOrError<FAnchorpointFileStates, FString> GetChangedFiles(const FString& InBaseCommitId, const FString& InTargetCommitId, const TArray<FString>& InFiles);
}
