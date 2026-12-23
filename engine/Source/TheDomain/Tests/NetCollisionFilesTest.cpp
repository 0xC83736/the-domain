// The realm server's collision files (core/nexus_server/realms/
// <Realm>.collision.json) must match the levels (ADR-012): the server moves
// characters against them. Loads each launch level in the editor, exports
// its collision and compares it with the checked-in file. When a level
// changes on purpose, re-run tools/setup/export_collision.py.
//
// Run with:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Net.CollisionFiles; Quit"

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Editor.h"
#include "Misc/FileHelper.h"
#include "NexusCollisionExport.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace NetCollisionFilesTest
{
    /** Checks the editor world's export against Realm's file. */
    class FCheckCommand : public IAutomationLatentCommand
    {
    public:
        FCheckCommand(FAutomationTestBase* InTest, FString InRealm) : Test(InTest), Realm(MoveTemp(InRealm)) {}

        virtual bool Update() override
        {
            UWorld* World = GEditor->GetEditorWorldContext().World();
            TArray<FString> Skipped;
            const FString Exported = UNexusCollisionExport::ExportWorld(World, Realm, &Skipped);
            for (const FString& S : Skipped)
            {
                Test->AddError(Realm + TEXT(": collision the server can't have: ") + S);
            }
            const FString Path = UNexusCollisionExport::CollisionFilePath(Realm);
            FString OnDisk;
            if (!Test->TestTrue(Realm + TEXT(" collision file: ") + Path, FFileHelper::LoadFileToString(OnDisk, *Path)))
            {
                return true;
            }
            OnDisk.ReplaceInline(TEXT("\r\n"), TEXT("\n")); // however git checked it out
            Test->TestTrue(Realm + TEXT(" has collision"), Exported.Contains(TEXT("\"actor\"")));
            if (OnDisk != Exported)
            {
                Test->AddError(Realm + TEXT(": the level's collision differs from ") + Path +
                               TEXT(": re-run tools/setup/export_collision.py"));
            }
            return true;
        }

    private:
        FAutomationTestBase* Test;
        FString Realm;
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNetCollisionFilesTest, "TheDomain.Net.CollisionFiles",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FNetCollisionFilesTest::RunTest(const FString& Parameters)
{
    for (const auto& [Realm, Map] : TArray<TPair<FString, FString>>{{TEXT("Concourse"), TEXT("/Game/Maps/L_Concourse")},
                                                                   {TEXT("Regolith"), TEXT("/Game/Maps/L_Regolith")}})
    {
        ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(Map));
        ADD_LATENT_AUTOMATION_COMMAND(NetCollisionFilesTest::FCheckCommand(this, Realm));
    }
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
