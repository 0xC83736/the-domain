// The realm server's realm files (core/nexus_server/realms/*.json) must
// match the maps (ADR-009, ADR-012): the server checks claims, works out
// who is near, builds the sandbox terrain and moves characters from them,
// so a zone moved, resized or reseeded in the editor without its file would
// put claims and terrain in the wrong place, and a character tuned without
// it would be corrected all the time. Loads each launch realm's map in PIE
// and compares every ANexusSandboxZone with a persistence id, and the
// player character's movement, against the realm's file.
//
// Run with:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Net.RealmFiles; Quit"

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Components/CapsuleComponent.h"
#include "Dom/JsonObject.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PhysicsVolume.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "NexusNetSubsystem.h"
#include "NexusPhysicsFFI.h"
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

    /** Each MoveParams field: its name in the realm file, and where it is in the struct. */
    struct FParamField
    {
        const TCHAR* Json;
        float NexusMoveParams::*Field;
    };
    const FParamField ParamFields[] = {
        {TEXT("capsule_radius"), &NexusMoveParams::CapsuleRadius},
        {TEXT("capsule_half_height"), &NexusMoveParams::CapsuleHalfHeight},
        {TEXT("max_walk_speed"), &NexusMoveParams::MaxWalkSpeed},
        {TEXT("max_acceleration"), &NexusMoveParams::MaxAcceleration},
        {TEXT("braking_deceleration_walking"), &NexusMoveParams::BrakingDecelerationWalking},
        {TEXT("braking_deceleration_falling"), &NexusMoveParams::BrakingDecelerationFalling},
        {TEXT("ground_friction"), &NexusMoveParams::GroundFriction},
        {TEXT("braking_friction_factor"), &NexusMoveParams::BrakingFrictionFactor},
        {TEXT("falling_lateral_friction"), &NexusMoveParams::FallingLateralFriction},
        {TEXT("air_control"), &NexusMoveParams::AirControl},
        {TEXT("air_control_boost_multiplier"), &NexusMoveParams::AirControlBoostMultiplier},
        {TEXT("air_control_boost_velocity_threshold"), &NexusMoveParams::AirControlBoostVelocityThreshold},
        {TEXT("jump_z_velocity"), &NexusMoveParams::JumpZVelocity},
        {TEXT("gravity_z"), &NexusMoveParams::GravityZ},
        {TEXT("terminal_velocity"), &NexusMoveParams::TerminalVelocity},
        {TEXT("max_step_height"), &NexusMoveParams::MaxStepHeight},
        {TEXT("walkable_floor_z"), &NexusMoveParams::WalkableFloorZ},
    };

    /** The character's movement as the server's mover takes it. */
    NexusMoveParams ParamsOf(const ACharacter* Char)
    {
        const UCharacterMovementComponent* M = Char->GetCharacterMovement();
        NexusMoveParams P;
        nexus_physics_default_params(&P);
        P.CapsuleRadius = Char->GetCapsuleComponent()->GetScaledCapsuleRadius();
        P.CapsuleHalfHeight = Char->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
        P.MaxWalkSpeed = M->MaxWalkSpeed;
        P.MaxAcceleration = M->MaxAcceleration;
        P.BrakingDecelerationWalking = M->BrakingDecelerationWalking;
        P.BrakingDecelerationFalling = M->BrakingDecelerationFalling;
        P.GroundFriction = M->GroundFriction;
        P.BrakingFrictionFactor = M->BrakingFrictionFactor;
        P.FallingLateralFriction = M->FallingLateralFriction;
        P.AirControl = M->AirControl;
        P.AirControlBoostMultiplier = M->AirControlBoostMultiplier;
        P.AirControlBoostVelocityThreshold = M->AirControlBoostVelocityThreshold;
        P.JumpZVelocity = M->JumpZVelocity;
        P.GravityZ = M->GetGravityZ();
        P.TerminalVelocity = M->GetPhysicsVolume() ? M->GetPhysicsVolume()->TerminalVelocity : P.TerminalVelocity;
        P.MaxStepHeight = M->MaxStepHeight;
        P.WalkableFloorZ = M->GetWalkableFloorZ();
        return P;
    }

    /** Checks Realm's file against its map; adds its steps to the test. */
    void AddRealm(FAutomationTestBase* T, const FString& Realm, const TCHAR* Map)
    {
        using namespace RealmTravelTest;
        const FString Path = FPaths::ConvertRelativePathToFull(
            FPaths::Combine(FPaths::ProjectDir(), TEXT("../core/nexus_server/realms/") + Realm + TEXT(".json")));
        FString Text;
        TSharedPtr<FJsonObject> Root;
        if (!T->TestTrue(TEXT("realm file: ") + Path, FFileHelper::LoadFileToString(Text, *Path)) ||
            !T->TestTrue(Realm + TEXT(" parses"),
                         FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) && Root.IsValid()))
        {
            return;
        }
        T->TestEqual(TEXT("realm name"), Root->GetStringField(TEXT("realm")), Realm);
        TMap<FString, TSharedPtr<FJsonObject>> Zones;
        for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("zones")))
        {
            const TSharedPtr<FJsonObject> Z = V->AsObject();
            Zones.Add(Z->GetStringField(TEXT("id")), Z);
        }
        // The file's character: the mover's defaults with the file's fields on top.
        NexusMoveParams Expected;
        nexus_physics_default_params(&Expected);
        const TSharedPtr<FJsonObject>* CharacterJson = nullptr;
        if (Root->TryGetObjectField(TEXT("character"), CharacterJson))
        {
            for (const FParamField& F : ParamFields)
            {
                double Value = 0.0;
                if ((*CharacterJson)->TryGetNumberField(F.Json, Value))
                {
                    Expected.*F.Field = float(Value);
                }
            }
        }

        TArray<FStep> Steps;
        const FString MapName = FPackageName::GetShortName(Map);
        Steps.Add([T, Zones, Expected, Realm, MapName](int32 Frame)
        {
            if (!ArrivedIn(T, *MapName, Frame))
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
                double VoxelCm = 50.0, Seed = 1337.0; // the server's defaults
                Z->TryGetNumberField(TEXT("voxel_cm"), VoxelCm);
                Z->TryGetNumberField(TEXT("seed"), Seed);
                T->TestEqual(Who + TEXT("voxel_cm matches VoxelSize"), VoxelCm, double(Actor->VoxelSize));
                T->TestEqual(Who + TEXT("seed matches Seed"), uint32(Seed), uint32(Actor->Seed));
                FVector Cells;
                T->TestTrue(Who + TEXT("cells"), ReadVector(Z, TEXT("cells"), Cells));
                T->TestEqual(Who + TEXT("cells match ZoneSizeInChunks"), Cells,
                             FVector(Actor->ZoneSizeInChunks.X, Actor->ZoneSizeInChunks.Y, Actor->ZoneSizeInChunks.Z));
                T->TestTrue(Who + TEXT("unrotated and unscaled (the server assumes so)"),
                            Actor->GetActorRotation().IsNearlyZero(0.01) &&
                                Actor->GetActorScale3D().Equals(FVector::OneVector, 0.001));
            }
            T->TestEqual(Realm + TEXT(": every zone in the file is in the map"), Seen, Zones.Num());

            if (const ACharacter* Char = Character(); T->TestNotNull(TEXT("the player character"), Char))
            {
                const NexusMoveParams Actual = ParamsOf(Char);
                for (const FParamField& F : ParamFields)
                {
                    T->TestEqual(Realm + TEXT(" character ") + F.Json, Actual.*F.Field, Expected.*F.Field,
                                 FMath::Max(0.01f, FMath::Abs(Expected.*F.Field) * 1e-4f));
                }
            }
            return true;
        });

        ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(Map));
        ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
        ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
        ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(T, MoveTemp(Steps)));
        ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNetRealmFilesTest, "TheDomain.Net.RealmFiles",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FNetRealmFilesTest::RunTest(const FString& Parameters)
{
    NetRealmFilesTest::AddRealm(this, TEXT("Regolith"), TEXT("/Game/Maps/L_Regolith"));
    NetRealmFilesTest::AddRealm(this, TEXT("Concourse"), RealmTravelTest::ConcourseMap);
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
