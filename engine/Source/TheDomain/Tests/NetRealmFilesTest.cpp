// The realm server's zone files (core/nexus_server/realms/*.json) must match
// the maps (ADR-009): the server checks claims and works out who is near
// from them, so a zone moved or resized in the editor without its file
// would put claims in the wrong place. Loads L_Regolith in PIE and compares
// every ANexusSandboxZone with a persistence id against Regolith.json.
//
// Run with:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Net.RealmFiles; Quit"

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Dom/JsonObject.h"
#include "EngineUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "NexusNetSubsystem.h"
#include "NexusSandboxZone.h"
#include "RealmTravelTestHelpers.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace NetRealmFilesTest
{
    /** Voxels per chunk edge (nexus_world). */
    constexpr int32 ChunkVoxels = 32;

    bool ReadVector(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, FVector& Out)
    {
        const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
        if (!Obj->TryGetArrayField(Field, A) || A->Num() != 3)
        {
            return false;
        }
        Out = FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
        return true;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNetRealmFilesTest, "TheDomain.Net.RealmFiles",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FNetRealmFilesTest::RunTest(const FString& Parameters)
{
    using namespace RealmTravelTest;
    using namespace NetRealmFilesTest;

    const FString Path = FPaths::ConvertRelativePathToFull(
        FPaths::Combine(FPaths::ProjectDir(), TEXT("../core/nexus_server/realms/Regolith.json")));
    FString Text;
    if (!TestTrue(TEXT("realm file: ") + Path, FFileHelper::LoadFileToString(Text, *Path)))
    {
        return true;
    }
    TSharedPtr<FJsonObject> Root;
    if (!TestTrue(TEXT("realm file parses"), FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) &&
                                                  Root.IsValid()))
    {
        return true;
    }
    TestEqual(TEXT("realm name"), Root->GetStringField(TEXT("realm")), FString(TEXT("Regolith")));
    TMap<FString, TSharedPtr<FJsonObject>> Zones;
    for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("zones")))
    {
        const TSharedPtr<FJsonObject> Z = V->AsObject();
        Zones.Add(Z->GetStringField(TEXT("id")), Z);
    }

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;
    Steps.Add([T, Zones](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Regolith"), Frame))
        {
            return false;
        }
        int32 Seen = 0;
        for (TActorIterator<ANexusSandboxZone> It(PIEWorld()); It; ++It)
        {
            const ANexusSandboxZone* Actor = *It;
            if (Actor->PersistenceId.IsEmpty())
            {
                continue;
            }
            ++Seen;
            const TSharedPtr<FJsonObject>* Found = Zones.Find(Actor->PersistenceId);
            if (!T->TestNotNull(TEXT("the realm file lists ") + Actor->PersistenceId, Found))
            {
                continue;
            }
            const TSharedPtr<FJsonObject>& Z = *Found;
            const FString Who = Actor->PersistenceId + TEXT(": ");
            FVector Origin;
            T->TestTrue(Who + TEXT("origin_cm"), ReadVector(Z, TEXT("origin_cm"), Origin));
            T->TestTrue(Who + TEXT("origin matches the actor ") + Actor->GetActorLocation().ToString(),
                        Origin.Equals(Actor->GetActorLocation(), 1.0));
            T->TestEqual(Who + TEXT("cell_cm is a chunk"), Z->GetNumberField(TEXT("cell_cm")),
                         double(Actor->VoxelSize * ChunkVoxels));
            FVector Cells;
            T->TestTrue(Who + TEXT("cells"), ReadVector(Z, TEXT("cells"), Cells));
            T->TestEqual(Who + TEXT("cells match ZoneSizeInChunks"), Cells,
                         FVector(Actor->ZoneSizeInChunks.X, Actor->ZoneSizeInChunks.Y, Actor->ZoneSizeInChunks.Z));
            T->TestTrue(Who + TEXT("unrotated and unscaled (the server assumes so)"),
                        Actor->GetActorRotation().IsNearlyZero(0.01) &&
                            Actor->GetActorScale3D().Equals(FVector::OneVector, 0.001));
        }
        T->TestEqual(TEXT("every zone in the file is in the map"), Seen, Zones.Num());
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Regolith")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

// -NexusServer=<ip:port> [-NexusPlayer=<id>] on the command line connects
// the game on start-up.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNetCommandLineTest, "TheDomain.Net.CommandLine",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FNetCommandLineTest::RunTest(const FString& Parameters)
{
    FString Address;
    int64 Player = -1;
    TestTrue(TEXT("names a server"),
             UNexusNetSubsystem::ParseCommandLine(TEXT("TheDomain -game -NexusServer=127.0.0.1:5000 -NexusPlayer=1001 -windowed"),
                                                  Address, Player));
    TestEqual(TEXT("the whole address"), Address, FString(TEXT("127.0.0.1:5000")));
    TestEqual(TEXT("player"), Player, int64(1001));
    TestTrue(TEXT("no player id"), UNexusNetSubsystem::ParseCommandLine(TEXT("-NexusServer=10.0.0.2:5000"), Address, Player));
    TestEqual(TEXT("address alone"), Address, FString(TEXT("10.0.0.2:5000")));
    TestEqual(TEXT("player 0 when absent"), Player, int64(0));
    TestFalse(TEXT("no server"), UNexusNetSubsystem::ParseCommandLine(TEXT("-game -windowed"), Address, Player));
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
