// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#include "AnchorpointCli.h"

#include <ISourceControlProvider.h>
#include <ISourceControlModule.h>

bool CompareVersions(const FString& Version1, const FString& Version2)
{
	FString AppPrefix = TEXT("app-");

	TArray<FString> Version1Parts;
	TArray<FString> Version2Parts;

	Version1.RightChop(AppPrefix.Len()).ParseIntoArray(Version1Parts, TEXT("."));
	Version2.RightChop(AppPrefix.Len()).ParseIntoArray(Version2Parts, TEXT("."));

	for (int i = 0; i < FMath::Max(Version1Parts.Num(), Version2Parts.Num()); i++)
	{
		int32 Part1 = (i < Version1Parts.Num()) ? FCString::Atoi(*Version1Parts[i]) : 0;
		int32 Part2 = (i < Version2Parts.Num()) ? FCString::Atoi(*Version2Parts[i]) : 0;

		if (Part1 != Part2)
		{
			return Part1 < Part2;
		}
	}

	return 0;
}

FAnchorpointCliModule& FAnchorpointCliModule::Get()
{
	return FModuleManager::LoadModuleChecked<FAnchorpointCliModule>("AnchorpointCli");
}

FAnchorpointCliModule* FAnchorpointCliModule::GetPtr()
{
	return FModuleManager::GetModulePtr<FAnchorpointCliModule>("AnchorpointCli");
}

FString FAnchorpointCliModule::GetInstallFolder() const
{
	static FString InstallDirectory;

	// In case some values are unset, let's find some good defaults 
	if (InstallDirectory.IsEmpty())
	{
		FString AnchorpointRootPath = FPlatformMisc::GetEnvironmentVariable(TEXT("ANCHORPOINT_ROOT"));
		if (!AnchorpointRootPath.IsEmpty()) {
			FPaths::NormalizeDirectoryName(AnchorpointRootPath);
			InstallDirectory = AnchorpointRootPath;
			return AnchorpointRootPath;
		}
		
#if PLATFORM_MAC
		InstallDirectory = TEXT("/Applications/Anchorpoint.app/Contents/Frameworks");
#elif PLATFORM_WINDOWS
		//TODO: In the future we might want to use a specific use environment, but for now we just scan the user's default installation directory
		FString AppDataLocalPath = FPlatformMisc::GetEnvironmentVariable(TEXT("LOCALAPPDATA"));
		FString AnchorpointVersionsPath = AppDataLocalPath / TEXT("Anchorpoint");

		TArray<FString> AnchorpointVersions;
		IFileManager::Get().FindFiles(AnchorpointVersions, *(AnchorpointVersionsPath / TEXT("*")), false, true);

		if (AnchorpointVersions.IsEmpty())
		{
			return TEXT("");
		}

		Algo::Sort(AnchorpointVersions, CompareVersions);

		FString ChosenVersion = AnchorpointVersionsPath / AnchorpointVersions.Last();
		FPaths::NormalizeDirectoryName(ChosenVersion);

		InstallDirectory = ChosenVersion;
#endif
	}

	return InstallDirectory;
}

FString FAnchorpointCliModule::GetCliPath() const
{
	const FString InstallFolder = GetInstallFolder();

#if PLATFORM_WINDOWS
	return InstallFolder / "ap.exe";
#elif PLATFORM_MAC
	return InstallFolder / "ap";
#endif
}

FString FAnchorpointCliModule::GetCliV2Path() const
{
	const FString ApExePath = FPlatformMisc::GetEnvironmentVariable(TEXT("AP_EXE"));
	if (!ApExePath.IsEmpty())
	{
		return ApExePath;
	}

#if PLATFORM_WINDOWS
	return FPlatformMisc::GetEnvironmentVariable(TEXT("ProgramFiles")) / TEXT("Anchorpoint") / TEXT("ap.exe");
#elif PLATFORM_MAC
	return TEXT("/Applications/Anchorpoint.app/Contents/MacOS/ap");
#endif
}

FString FAnchorpointCliModule::GetApplicationPath() const
{
	if (IsCliV2())
	{
		const FString InstallV2Folder = FPaths::GetPath(GetCliV2Path());

#if PLATFORM_WINDOWS
		return InstallV2Folder / "Anchorpoint for Lore.exe";
#elif PLATFORM_MAC
		return InstallV2Folder / "Anchorpoint for Lore";
#endif
	}

	const FString InstallFolder = GetInstallFolder();

#if PLATFORM_WINDOWS
	return InstallFolder / "Anchorpoint.exe";
#elif PLATFORM_MAC
	return InstallFolder / "Anchorpoint";
#endif
}

bool FAnchorpointCliModule::IsCurrentProvider() const
{
	ISourceControlProvider& Provider = ISourceControlModule::Get().GetProvider();
	return Provider.IsEnabled() && Provider.GetName().ToString().Contains(TEXT("Anchorpoint"));
}

bool FAnchorpointCliModule::IsCliV2() const
{
	return false;
}

IMPLEMENT_MODULE(FAnchorpointCliModule, AnchorpointCli)