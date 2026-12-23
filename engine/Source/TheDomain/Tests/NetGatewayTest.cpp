// Signing in through the gateway (ADR-014), in PIE against a real
// nexus_gateway and nexus_server sharing a freshly made key (no development
// key anywhere): an unknown account can't sign in; making one signs in, and
// the game follows the player into Regolith's server with a real ticket, as
// the account's player id; walking through the portal to the Concourse,
// which has no server here, leaves Regolith's and says so; signing out ends
// it, and a wrong password is refused.
//
// Needs target/release/nexus_server.exe and nexus_gateway.exe (cargo build
// --release --workspace, which build.bat does). Run with:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Net.Gateway; Quit"

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Engine/GameInstance.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "NexusGatewaySubsystem.h"
#include "NexusNetSubsystem.h"
#include "NexusPauseMenuComponent.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace NetGatewayTest
{
    using namespace RealmTravelTest;

    const TCHAR* Name = TEXT("Tester");
    const TCHAR* Password = TEXT("correct horse");

    template <typename T>
    T* Sub()
    {
        UWorld* World = PIEWorld();
        UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
        return GI ? GI->GetSubsystem<T>() : nullptr;
    }

    UNexusGatewaySubsystem* Gate() { return Sub<UNexusGatewaySubsystem>(); }
    UNexusNetSubsystem* Net() { return Sub<UNexusNetSubsystem>(); }

    FString Exe(const TCHAR* File)
    {
        return FPaths::ConvertRelativePathToFull(
            FPaths::Combine(FPaths::ProjectDir(), TEXT("../target/release"), File));
    }

    FProcHandle Launch(const FString& Path, const FString& Args)
    {
        return FPlatformProcess::CreateProc(*Path, *Args, /*bLaunchDetached=*/false, /*bLaunchHidden=*/true,
                                            /*bLaunchReallyHidden=*/true, nullptr, 0, nullptr, nullptr);
    }

    void Stop(FProcHandle& Proc)
    {
        if (Proc.IsValid())
        {
            FPlatformProcess::TerminateProc(Proc, /*KillTree=*/true);
            FPlatformProcess::CloseProc(Proc);
            Proc.Reset();
        }
    }

    struct FState
    {
        FProcHandle Server;
        FProcHandle Gateway;
        double Deadline = 0.0;
        double NextTry = 0.0;

        ~FState()
        {
            Stop(Server);
            Stop(Gateway);
        }

        void Arm(double Seconds) { Deadline = FPlatformTime::Seconds() + Seconds; }
        bool TimedOut() const { return FPlatformTime::Seconds() > Deadline; }
    };

    bool Idle() { return Gate()->GetAccountState() != ENexusAccountState::SigningIn; }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNetGatewayTest, "TheDomain.Net.Gateway",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FNetGatewayTest::RunTest(const FString& Parameters)
{
    using namespace NetGatewayTest;

    const FString ServerExe = Exe(TEXT("nexus_server.exe"));
    const FString GatewayExe = Exe(TEXT("nexus_gateway.exe"));
    if (!TestTrue(TEXT("nexus_server built: ") + ServerExe, FPaths::FileExists(ServerExe)) ||
        !TestTrue(TEXT("nexus_gateway built: ") + GatewayExe, FPaths::FileExists(GatewayExe)))
    {
        return true;
    }

    // A fresh key and an empty account database, just for this run.
    const FString Dir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("NetGatewayTest")));
    IFileManager::Get().DeleteDirectory(*Dir, /*RequireExists=*/false, /*Tree=*/true);
    IFileManager::Get().MakeDirectory(*Dir, /*Tree=*/true);
    const FString KeyFile = FPaths::Combine(Dir, TEXT("ticket.key"));
    TArray<uint8> Key;
    for (int32 i = 0; i < 32; ++i)
    {
        Key.Add(static_cast<uint8>(FMath::RandRange(0, 255)));
    }
    if (!TestTrue(TEXT("key written"), FFileHelper::SaveArrayToFile(Key, *KeyFile)))
    {
        return true;
    }

    TSharedRef<FState> S = MakeShared<FState>();
    S->Server = Launch(ServerExe, FString::Printf(TEXT("--realm Regolith --port 5714 --no-save --key-file \"%s\""), *KeyFile));
    S->Gateway = Launch(GatewayExe,
                        FString::Printf(TEXT("--bind 127.0.0.1:8714 --key-file \"%s\" --db \"%s\" --realm Regolith=127.0.0.1:5714"),
                                        *KeyFile, *FPaths::Combine(Dir, TEXT("accounts.db"))));
    if (!TestTrue(TEXT("nexus_server started"), S->Server.IsValid()) ||
        !TestTrue(TEXT("nexus_gateway started"), S->Gateway.IsValid()))
    {
        return true;
    }

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;

    // 1. Nobody called Tester yet: signing in is refused (retrying while the gateway starts).
    Steps.Add([T](int32 Frame) { return ArrivedIn(T, TEXT("L_Regolith"), Frame); });
    Steps.Add([T, S](int32)
    {
        if (!T->TestNotNull(TEXT("gateway subsystem"), Gate()))
        {
            return true;
        }
        T->TestEqual(TEXT("signed out at first"), Gate()->GetAccountState(), ENexusAccountState::SignedOut);
        Gate()->SetGatewayUrl(TEXT("127.0.0.1:8714/"));
        T->TestEqual(TEXT("the URL is tidied"), Gate()->GetGatewayUrl(), FString(TEXT("http://127.0.0.1:8714")));
        S->Arm(15.0);
        return true;
    });
    Steps.Add([T, S](int32)
    {
        if (!Idle())
        {
            return false;
        }
        const FString Error = Gate()->GetLastError();
        const bool bAnswered = Error.Contains(TEXT("wrong name or password"));
        if (!bAnswered && !S->TimedOut())
        {
            if (FPlatformTime::Seconds() > S->NextTry) // not up yet: knock again
            {
                S->NextTry = FPlatformTime::Seconds() + 0.5;
                Gate()->SignIn(Name, Password);
            }
            return false;
        }
        T->TestTrue(FString::Printf(TEXT("an unknown account is refused (got '%s')"), *Error), bAnswered);
        T->TestEqual(TEXT("still signed out"), Gate()->GetAccountState(), ENexusAccountState::SignedOut);
        T->TestTrue(TEXT("make the account"), Gate()->SignUp(Name, Password));
        S->Arm(10.0);
        return true;
    });

    // 2. Signed in as the new account; the game joins Regolith's server as that player.
    Steps.Add([T, S](int32)
    {
        if (!Idle() && !S->TimedOut())
        {
            return false;
        }
        if (!T->TestEqual(TEXT("signed in"), Gate()->GetAccountState(), ENexusAccountState::SignedIn))
        {
            T->AddError(Gate()->GetLastError());
            return true;
        }
        T->TestEqual(TEXT("as Tester"), Gate()->GetAccountName(), FString(Name));
        T->TestTrue(TEXT("with a player id"), Gate()->GetAccountPlayerId() > 0);
        S->Arm(20.0); // the server builds its terrain at start
        return true;
    });
    Steps.Add([T, S](int32)
    {
        if (Net()->GetState() != ENexusNetState::Connected && !S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("connected to the realm server"), Net()->GetState(), ENexusNetState::Connected);
        T->TestEqual(TEXT("as the account's player"), Net()->GetPlayerId(), Gate()->GetAccountPlayerId());
        T->TestEqual(TEXT("Regolith's"), Net()->GetRealm(), FString(TEXT("Regolith")));
        T->TestEqual(TEXT("with Regolith's ticket"), Gate()->GetTicketRealm(), FName(TEXT("Regolith")));
        T->TestTrue(TEXT("no error"), Gate()->GetLastError().IsEmpty());

        // The pause menu's account page opens, and Escape's "back" leaves it.
        if (UNexusPauseMenuComponent* Menu = Character()->FindComponentByClass<UNexusPauseMenuComponent>())
        {
            Menu->Open();
            Menu->ShowAccount(true);
            T->TestTrue(TEXT("account page"), Menu->IsShowingAccount());
            T->TestTrue(TEXT("back to the main page"), Menu->ShowMainPage());
            T->TestFalse(TEXT("off the account page"), Menu->IsShowingAccount());
            Menu->Close();
        }

        // 3. Through the portal to the Concourse, which no server runs here.
        const ANexusZoneVolume* Portal = PortalTo(TEXT("Concourse"));
        if (T->TestNotNull(TEXT("a portal to the Concourse"), Portal))
        {
            WalkInto(Character(), Portal);
        }
        return true;
    });
    Steps.Add([T](int32 Frame) { return ArrivedIn(T, TEXT("L_Concourse"), Frame); });
    Steps.Add([T, S](int32 Frame)
    {
        if (Frame == 0)
        {
            S->Arm(10.0);
        }
        if (!Gate()->GetLastError().Contains(TEXT("Concourse")) && !S->TimedOut())
        {
            return false;
        }
        T->TestTrue(FString::Printf(TEXT("told no server runs the Concourse (got '%s')"), *Gate()->GetLastError()),
                    Gate()->GetLastError().Contains(TEXT("no server runs Concourse")));
        T->TestEqual(TEXT("left Regolith's server"), Net()->GetState(), ENexusNetState::Offline);
        T->TestEqual(TEXT("still signed in"), Gate()->GetAccountState(), ENexusAccountState::SignedIn);

        // 4. Sign out, then a wrong password is refused.
        Gate()->SignOut();
        T->TestEqual(TEXT("signed out"), Gate()->GetAccountState(), ENexusAccountState::SignedOut);
        T->TestEqual(TEXT("no account"), Gate()->GetAccountPlayerId(), int64(0));
        T->TestTrue(TEXT("sign in with the wrong password"), Gate()->SignIn(Name, TEXT("wrong horse")));
        S->Arm(10.0);
        return true;
    });
    Steps.Add([T, S](int32)
    {
        if (!Idle() && !S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("the wrong password is refused"), Gate()->GetAccountState(), ENexusAccountState::SignedOut);
        T->TestTrue(FString::Printf(TEXT("and says so (got '%s')"), *Gate()->GetLastError()),
                    Gate()->GetLastError().Contains(TEXT("wrong name or password")));
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Regolith")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([S]() mutable {
        Stop(S->Server);
        Stop(S->Gateway);
    }, 0.f));
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
