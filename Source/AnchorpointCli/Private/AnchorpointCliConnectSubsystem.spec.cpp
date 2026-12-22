// Copyright (C) 2024-2025 Anchorpoint Software GmbH. All rights reserved.

#include <Misc/AutomationTest.h>

#include "AnchorpointCliConnectSubsystem.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(AnchorpointCliConnectSubsystemTests, "Anchorpoint.CliConnect", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool AnchorpointCliConnectSubsystemTests::RunTest(const FString& InParameters)
{
	const FString SingleRawMessage = TEXT(R"({"id":"2a267501-00e2-4d3d-bf20-484669794ddc","type":"project dirty"})");

	TOptional<TArray<FAnchorpointConnectMessage>> SingleParsedMessage = FAnchorpointConnectMessage::ParseStringToMessages(SingleRawMessage);
	TestTrue(TEXT("Passing message is parsed correctly"), SingleParsedMessage.IsSet());
	TestEqual(TEXT("Parsed message count"), SingleParsedMessage.GetValue().Num(), 1);
	TestEqual(TEXT("Parsed message ID"), SingleParsedMessage.GetValue()[0].Id, TEXT("2a267501-00e2-4d3d-bf20-484669794ddc"));
	TestEqual(TEXT("Parsed message type"), SingleParsedMessage.GetValue()[0].Type, TEXT("project dirty"));

	const FString DoubleRawMessage = TEXT(R"({"files":["Content/__ExternalActors__/ThirdPerson/Maps/ThirdPersonMap/1/29/Y97TNNVVOX822SLKQSOH6C.uasset"],"id":"35ce170a-65ba-4f7a-974e-0691160311b6","type":"files locked"}
											{"files":["Content/EF_Lewis/Materials/banner_Mat.uasset"],"id":"42e1245c-0fe9-413e-a132-29eef7fb6856","type":"files locked"})");

	TOptional<TArray<FAnchorpointConnectMessage>> DoubleParsedMessage = FAnchorpointConnectMessage::ParseStringToMessages(DoubleRawMessage);
	TestTrue(TEXT("Passing message is parsed correctly"), DoubleParsedMessage.IsSet());
	TestEqual(TEXT("Parsed message count"), DoubleParsedMessage.GetValue().Num(), 2);
	TestEqual(TEXT("Parsed message ID"), DoubleParsedMessage.GetValue()[0].Id, TEXT("35ce170a-65ba-4f7a-974e-0691160311b6"));
	TestEqual(TEXT("Parsed message type"), DoubleParsedMessage.GetValue()[0].Type, TEXT("files locked"));
	TestEqual(TEXT("Parsed message ID"), DoubleParsedMessage.GetValue()[1].Id, TEXT("42e1245c-0fe9-413e-a132-29eef7fb6856"));
	TestEqual(TEXT("Parsed message type"), DoubleParsedMessage.GetValue()[1].Type, TEXT("files locked"));

	const FString HalfRawMessage = TEXT(R"({"files":["Content/EF_Lewis/Materials/banner_Mat.uasset","Content/__Externa)");

	TOptional<TArray<FAnchorpointConnectMessage>> HalfParsedMessage = FAnchorpointConnectMessage::ParseStringToMessages(HalfRawMessage);
	TestFalse(TEXT("Passing message is NOT parsed"), HalfParsedMessage.IsSet());

	const FString ComplexRawMessage = TEXT(R"({"files":["Game/Content/__ExternalActors__/Secret/OFPA-Level/D/JD/ZCPS3KOVH1X3N2GEBFLBJF.uasset"],"id":"508e8b36-1399-4589-9632-be6c601e95b5","type":"files locked"}
											{"files":["Game/Content/__ExternalActors__/Secret/OFPA-Level/5/YL/EON3VAINAF1FMQK6N3A9TV.uasset",
												"Game/Content/__ExternalActors__/Secret/OFPA-Level/8/UE/MXN2L5G6T77DQNH5MLG1X0.uasset"],"id":"5a5930cb-53cb-4880-bed4-1d67c26ef6bc","type":"files unlocked"}
											{"files":["Game/Content/__ExternalActors__/Secret/OFPA-Level/0/NQ/HQQDWD3GM72M4DZ2NF0P65.uasset"],"id":"45f99b1d-d2d1-4130-959c-1a1943df8578","type":"files locked"}
											{"files":["Game/Content/__ExternalActors__/Secret/OFPA-Level/A/Z3/10JXJNQ3BGISCD2X8I98FS.uasset"],"id":"baa93f94-f3ed-4c4d-b70e-027b994080db","type":"files locked"})");

	TOptional<TArray<FAnchorpointConnectMessage>> ComplexParsedMessages = FAnchorpointConnectMessage::ParseStringToMessages(ComplexRawMessage);
	TestTrue(TEXT("Complex message parsing should succeed"), ComplexParsedMessages.IsSet());
	TestTrue(TEXT("Complex message should contain 4 messages"), ComplexParsedMessages->Num() == 4);

	const FString NestedRawMessage = TEXT(R"({"files":["Content/EF_Lewis/Materials/banner_Mat.uasset"],"id":"7c1d5e2a-8f43-4b6e-9a10-3e5f2b7d4c91","type":"files locked","lock":{"holder":{"name":"Anchorpoint"}}}
											{"id":"9e2f6a3b-1c54-4d7f-8b21-4f6a3c8e5d02","type":"project dirty"})");

	TOptional<TArray<FAnchorpointConnectMessage>> NestedParsedMessage = FAnchorpointConnectMessage::ParseStringToMessages(NestedRawMessage);
	TestTrue(TEXT("Passing message is parsed correctly"), NestedParsedMessage.IsSet());
	TestEqual(TEXT("Parsed message count"), NestedParsedMessage.GetValue().Num(), 2);
	TestEqual(TEXT("Parsed message ID"), NestedParsedMessage.GetValue()[0].Id, TEXT("7c1d5e2a-8f43-4b6e-9a10-3e5f2b7d4c91"));
	TestEqual(TEXT("Parsed message type"), NestedParsedMessage.GetValue()[0].Type, TEXT("files locked"));
	TestEqual(TEXT("Parsed message ID"), NestedParsedMessage.GetValue()[1].Id, TEXT("9e2f6a3b-1c54-4d7f-8b21-4f6a3c8e5d02"));
	TestEqual(TEXT("Parsed message type"), NestedParsedMessage.GetValue()[1].Type, TEXT("project dirty"));

	const FString BracesInStringRawMessage = TEXT(R"({"files":["Content/Maps/Level_{Day}.umap"],"id":"1a3b5c7d-9e2f-4a6b-8c1d-3e5f7a9b2c4d","type":"files \"locked\""})");

	TOptional<TArray<FAnchorpointConnectMessage>> BracesInStringParsedMessage = FAnchorpointConnectMessage::ParseStringToMessages(BracesInStringRawMessage);
	TestTrue(TEXT("Passing message is parsed correctly"), BracesInStringParsedMessage.IsSet());
	TestEqual(TEXT("Parsed message count"), BracesInStringParsedMessage.GetValue().Num(), 1);
	TestEqual(TEXT("Parsed message ID"), BracesInStringParsedMessage.GetValue()[0].Id, TEXT("1a3b5c7d-9e2f-4a6b-8c1d-3e5f7a9b2c4d"));
	TestEqual(TEXT("Parsed message type"), BracesInStringParsedMessage.GetValue()[0].Type, TEXT("files \"locked\""));

	const FString StrayTextRawMessage = TEXT(R"(Anchorpoint CLI started
											{"id":"4d6f8a1c-3e5b-4c7d-9f2a-6b8d1e3f5a7c","type":"project dirty"})");

	TOptional<TArray<FAnchorpointConnectMessage>> StrayTextParsedMessage = FAnchorpointConnectMessage::ParseStringToMessages(StrayTextRawMessage);
	TestTrue(TEXT("Passing message is parsed correctly"), StrayTextParsedMessage.IsSet());
	TestEqual(TEXT("Parsed message count"), StrayTextParsedMessage.GetValue().Num(), 1);
	TestEqual(TEXT("Parsed message ID"), StrayTextParsedMessage.GetValue()[0].Id, TEXT("4d6f8a1c-3e5b-4c7d-9f2a-6b8d1e3f5a7c"));
	TestEqual(TEXT("Parsed message type"), StrayTextParsedMessage.GetValue()[0].Type, TEXT("project dirty"));

	return true;
}