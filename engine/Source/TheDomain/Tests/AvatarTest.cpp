// The player's avatar.
//
// TheDomain.Player.AvatarAppearance: the appearance's JSON round trip,
// clamping and random looks (no PIE).
//
// TheDomain.Player.Avatar, in PIE starting on /Game/Maps/L_Concourse:
// an appearance dresses the body and its first-person copy (Quinn, paint,
// height, helmet and jetpack); first person hides the add-ons from the
// owner; P opens the avatar editor and turns the camera round; closing it
// saves the profile; and the look is still there after walking through the
// gate to Regolith. The test puts back any profile that was there before.
//
// Run headless:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Player.Avatar; Quit"
//       -unattended -nullrhi -nosplash

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/SpringArmComponent.h"
#include "HAL/FileManager.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "NexusAvatarComponent.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAvatarAppearanceTest, "TheDomain.Player.AvatarAppearance",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAvatarAppearanceTest::RunTest(const FString& Parameters)
{
    FNexusAvatarAppearance A;
    A.Body = ENexusAvatarBody::Quinn;
    A.SuitColor = FLinearColor(0.8f, 0.12f, 0.1f);
    A.TrimColor = FLinearColor(0.2f, 0.21f, 0.23f);
    A.AccentColor = FLinearColor(0.f, 0.9f, 0.9f);
    A.Finish = ENexusAvatarFinish::Metallic;
    A.Height = 1.07f;
    A.Headgear = ENexusAvatarHeadgear::Antenna;
    A.Backpack = ENexusAvatarBackpack::Jetpack;

    FNexusAvatarAppearance Back;
    TestTrue(TEXT("JSON reads back"), FNexusAvatarAppearance::FromJson(A.ToJson(), Back));
    TestTrue(TEXT("JSON round trip keeps every field"), Back == A);

    TestFalse(TEXT("garbage is rejected"), FNexusAvatarAppearance::FromJson(TEXT("not json"), Back));

    // The network block (ADR-011).
    const TArray<uint8> Block = A.ToBlock();
    TestEqual(TEXT("a look is 25 bytes"), Block.Num(), 25);
    FNexusAvatarAppearance FromNet;
    TestTrue(TEXT("block reads back"), FNexusAvatarAppearance::FromBlock(Block, FromNet));
    TestTrue(TEXT("block round trip keeps every field"), FromNet == A);
    TestTrue(TEXT("same look, same block"), FromNet.ToBlock() == Block);
    TestNotEqual(TEXT("another look, another block"), FNexusAvatarAppearance().ToBlock(), Block);
    TArray<uint8> Future = Block;
    Future[0] = 99;
    TestFalse(TEXT("unknown block versions are refused"), FNexusAvatarAppearance::FromBlock(Future, FromNet));
    TestFalse(TEXT("short blocks are refused"),
              FNexusAvatarAppearance::FromBlock(TConstArrayView<uint8>(Block.GetData(), 10), FromNet));
    TArray<uint8> Hostile = Block;
    Hostile[1] = 200; // no such body
    TestTrue(TEXT("hostile enum values read"), FNexusAvatarAppearance::FromBlock(Hostile, FromNet));
    TestEqual(TEXT("and are sanitized"), FromNet.Body, ENexusAvatarBody::Quinn);

    FNexusAvatarAppearance Partial;
    TestTrue(TEXT("partial JSON reads"),
             FNexusAvatarAppearance::FromJson(TEXT("{\"body\":\"Quinn\",\"headgear\":\"Crown\",\"height\":7}"), Partial));
    TestEqual(TEXT("known field read"), Partial.Body, ENexusAvatarBody::Quinn);
    TestEqual(TEXT("unknown headgear keeps the default"), Partial.Headgear, ENexusAvatarHeadgear::None);
    TestEqual(TEXT("height clamped"), Partial.Height, FNexusAvatarAppearance::MaxHeight);
    TestTrue(TEXT("missing colour keeps the default"), Partial.SuitColor.Equals(FNexusAvatarAppearance().SuitColor));

    FNexusAvatarAppearance Wild;
    Wild.SuitColor = FLinearColor(4.f, -1.f, 0.5f);
    Wild.Height = 0.2f;
    Wild.Backpack = static_cast<ENexusAvatarBackpack>(200);
    Wild.Sanitize();
    TestTrue(TEXT("colour clamped"), Wild.SuitColor.Equals(FLinearColor(1.f, 0.f, 0.5f)));
    TestEqual(TEXT("height clamped up"), Wild.Height, FNexusAvatarAppearance::MinHeight);
    TestEqual(TEXT("enum clamped"), Wild.Backpack, ENexusAvatarBackpack::Jetpack);

    FRandomStream Stream(1969);
    for (int32 i = 0; i < 20; ++i)
    {
        FNexusAvatarAppearance R = FNexusAvatarAppearance::Random(Stream);
        FNexusAvatarAppearance Clean = R;
        Clean.Sanitize();
        TestTrue(TEXT("random looks are already in range"), Clean == R);
        TestTrue(TEXT("random suit comes from the palette"), FNexusAvatarAppearance::Palette().ContainsByPredicate(
                                                                 [&](const FLinearColor& C) { return C.Equals(R.SuitColor); }));
    }
    return true;
}

namespace AvatarTest
{
    using namespace RealmTravelTest;

    UNexusAvatarComponent* Avatar()
    {
        ACharacter* Char = Character();
        return Char ? Char->FindComponentByClass<UNexusAvatarComponent>() : nullptr;
    }

    FNexusAvatarAppearance TestLook()
    {
        FNexusAvatarAppearance A;
        A.Body = ENexusAvatarBody::Quinn;
        A.SuitColor = FLinearColor(0.8f, 0.12f, 0.1f);
        A.TrimColor = FLinearColor(0.2f, 0.21f, 0.23f);
        A.AccentColor = FLinearColor(0.f, 0.9f, 0.9f);
        A.Finish = ENexusAvatarFinish::Metallic;
        A.Height = 1.08f;
        A.Headgear = ENexusAvatarHeadgear::Helmet;
        A.Backpack = ENexusAvatarBackpack::Jetpack;
        return A;
    }

    /** Checks the character is dressed in TestLook. */
    void CheckDressed(FAutomationTestBase* T, const FString& Where)
    {
        ACharacter* Char = Character();
        UNexusAvatarComponent* Av = Avatar();
        if (!T->TestNotNull(TEXT("avatar on the player ") + Where, Av))
        {
            return;
        }
        T->TestTrue(TEXT("appearance ") + Where, Av->GetAppearance() == TestLook());

        TArray<USkeletalMeshComponent*> Meshes;
        Char->GetComponents(Meshes);
        T->TestEqual(TEXT("body and first-person meshes ") + Where, Meshes.Num(), 2);
        for (USkeletalMeshComponent* Mesh : Meshes)
        {
            T->TestEqual(TEXT("Quinn on ") + Mesh->GetName() + TEXT(" ") + Where,
                         Mesh->GetSkeletalMeshAsset() ? Mesh->GetSkeletalMeshAsset()->GetName() : FString(),
                         FString(TEXT("SKM_Quinn_Simple")));
        }
        USkeletalMeshComponent* Body = Char->GetMesh();
        UMaterialInstanceDynamic* Torso = Cast<UMaterialInstanceDynamic>(Body->GetMaterial(1));
        UMaterialInstanceDynamic* Legs = Cast<UMaterialInstanceDynamic>(Body->GetMaterial(0));
        if (T->TestNotNull(TEXT("torso paint ") + Where, Torso) && T->TestNotNull(TEXT("trim paint ") + Where, Legs))
        {
            T->TestTrue(TEXT("torso is the suit colour ") + Where,
                        Torso->K2_GetVectorParameterValue(TEXT("Paint Tint")).Equals(TestLook().SuitColor, 1e-3f));
            T->TestTrue(TEXT("head and legs are the trim colour ") + Where,
                        Legs->K2_GetVectorParameterValue(TEXT("Paint Tint")).Equals(TestLook().TrimColor, 1e-3f));
            T->TestEqual(TEXT("metallic finish ") + Where, Torso->K2_GetScalarParameterValue(TEXT("MetalPaintMetallic")), 1.f);
        }
        T->TestNearlyEqual(TEXT("height ") + Where, Body->GetRelativeScale3D().Z, 1.08, 1e-3);
        // Helmet: shell + visor. Jetpack: frame + 2 tanks + 2 nozzles.
        T->TestEqual(TEXT("headgear and backpack parts ") + Where, Av->GetAttachments().Num(), 7);
        for (const UStaticMeshComponent* Part : Av->GetAttachments())
        {
            T->TestTrue(TEXT("part attached to the body ") + Where, Part && Part->GetAttachParent() == Body);
        }
    }

    void Key(const FKey& InKey, EInputEvent Event)
    {
        if (APlayerController* Controller = PC())
        {
            Controller->InputKey(FInputKeyEventArgs::CreateSimulated(InKey, Event, Event == IE_Pressed ? 1.f : 0.f, 1));
        }
    }

    void CallToggleCamera()
    {
        ACharacter* Char = Character();
        if (UFunction* Fn = Char->FindFunction(TEXT("ToggleCameraView")))
        {
            Char->ProcessEvent(Fn, nullptr);
        }
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAvatarTest, "TheDomain.Player.Avatar",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAvatarTest::RunTest(const FString& Parameters)
{
    using namespace AvatarTest;

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;

    // Keep the developer's own avatar safe: move it aside, put it back at the end.
    const FString Profile = UNexusAvatarComponent::GetProfilePath();
    TSharedRef<FString> Saved = MakeShared<FString>();
    TSharedRef<bool> bHadProfile = MakeShared<bool>(FFileHelper::LoadFileToString(*Saved, *Profile));
    IFileManager::Get().Delete(*Profile, false, true, true);
    TSharedRef<FRotator> BoomRotation = MakeShared<FRotator>();

    // 1. Arrive with the default look, then dress up.
    Steps.Add([T](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Concourse"), Frame) || Frame < 10)
        {
            return false;
        }
        UNexusAvatarComponent* Av = Avatar();
        if (!T->TestNotNull(TEXT("avatar on the player"), Av))
        {
            return true;
        }
        T->TestTrue(TEXT("default look without a profile"), Av->GetAppearance() == FNexusAvatarAppearance());
        T->TestEqual(TEXT("no add-ons by default"), Av->GetAttachments().Num(), 0);
        Av->SetAppearance(TestLook());
        CheckDressed(T, TEXT("after dressing"));
        return true;
    });

    // 2. First person hides the add-ons from the owner, like the body.
    Steps.Add([T](int32 Frame)
    {
        if (Frame == 0)
        {
            CallToggleCamera();
            return false;
        }
        for (const UStaticMeshComponent* Part : Avatar()->GetAttachments())
        {
            T->TestTrue(TEXT("part hidden from the owner in first person"), Part->bOwnerNoSee);
        }
        CallToggleCamera();
        for (const UStaticMeshComponent* Part : Avatar()->GetAttachments())
        {
            T->TestFalse(TEXT("part visible again in third person"), Part->bOwnerNoSee);
        }
        return true;
    });

    // 3. P opens the editor and turns the camera round; closing saves.
    Steps.Add([T, BoomRotation](int32 Frame)
    {
        USpringArmComponent* Boom = Character()->FindComponentByClass<USpringArmComponent>();
        if (Frame == 0)
        {
            *BoomRotation = Boom->GetRelativeRotation();
            Key(EKeys::P, IE_Pressed);
            return false;
        }
        if (Frame == 1)
        {
            Key(EKeys::P, IE_Released);
            return false;
        }
        if (Frame < 4)
        {
            return false;
        }
        T->TestTrue(TEXT("P opens the avatar editor"), Avatar()->IsEditorOpen());
        T->TestFalse(TEXT("the camera stops following the mouse"), Boom->bUsePawnControlRotation);
        T->TestNearlyEqual(TEXT("the camera turns to face the avatar"), Boom->GetRelativeRotation().Yaw, 160.0, 0.1);
        Avatar()->CloseEditor();
        T->TestFalse(TEXT("the editor closes"), Avatar()->IsEditorOpen());
        T->TestTrue(TEXT("the camera follows the mouse again"), Boom->bUsePawnControlRotation);
        T->TestTrue(TEXT("the camera is back where it was"), Boom->GetRelativeRotation().Equals(*BoomRotation, 0.1));
        return true;
    });
    Steps.Add([T, Profile](int32)
    {
        FString Json;
        FNexusAvatarAppearance Read;
        T->TestTrue(TEXT("closing the editor saved the profile"),
                    FFileHelper::LoadFileToString(Json, *Profile) && FNexusAvatarAppearance::FromJson(Json, Read));
        T->TestTrue(TEXT("the saved profile is the current look"), Read == TestLook());
        return true;
    });

    // 4. Through the gate to Regolith: the new pawn loads the same look.
    Steps.Add([T](int32)
    {
        if (const ANexusZoneVolume* Gate = PortalTo(TEXT("Regolith")); T->TestNotNull(TEXT("gate to Regolith"), Gate))
        {
            WalkInto(Character(), Gate);
        }
        return true;
    });
    Steps.Add([T](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Regolith"), Frame) || Frame < 10)
        {
            return false;
        }
        CheckDressed(T, TEXT("in Regolith"));
        return true;
    });

    // Put the developer's profile back.
    Steps.Add([Profile, Saved, bHadProfile](int32)
    {
        IFileManager::Get().Delete(*Profile, false, true, true);
        if (*bHadProfile)
        {
            FFileHelper::SaveStringToFile(*Saved, *Profile);
        }
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Concourse")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
