#include "NexusNetSubsystem.h"

#include "Engine/GameInstance.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "NexusAvatarComponent.h"
#include "NexusHealthComponent.h"
#include "NexusNetFFI.h"
#include "NexusRemotePlayer.h"
#include "NexusRemoteNpc.h"
#include "NexusSandboxZone.h"

DEFINE_LOG_CATEGORY(LogNexusNet);

namespace
{
FString EventText(const NexusNetEvent& Event)
{
    return UTF8_TO_TCHAR(Event.text);
}

UNexusNetSubsystem* NetFor(UWorld* World)
{
    UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
    return GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr;
}

FAutoConsoleCommandWithWorldAndArgs ConnectCommand(
    TEXT("nexus.Connect"),
    TEXT("Connects to a realm server started with --dev: nexus.Connect <ip:port> [player id]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World) {
        UNexusNetSubsystem* Net = NetFor(World);
        if (!Net || Args.Num() < 1)
        {
            UE_LOG(LogNexusNet, Warning, TEXT("usage: nexus.Connect <ip:port> [player id]"));
            return;
        }
        const int64 Player = Args.Num() > 1 ? FCString::Atoi64(*Args[1]) : FMath::RandRange(1000, 1000000);
        Net->ConnectDev(Args[0], Player);
    }));

FAutoConsoleCommandWithWorldAndArgs DisconnectCommand(
    TEXT("nexus.Disconnect"), TEXT("Leaves the realm server."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* World) {
        if (UNexusNetSubsystem* Net = NetFor(World))
        {
            Net->Disconnect();
        }
    }));

FAutoConsoleCommandWithWorldAndArgs ClaimCommand(
    TEXT("nexus.Claim"), TEXT("Asks the realm server for a claim: nexus.Claim <zone> <x> <y> <z>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World) {
        UNexusNetSubsystem* Net = NetFor(World);
        if (!Net || Args.Num() < 4)
        {
            UE_LOG(LogNexusNet, Warning, TEXT("usage: nexus.Claim <zone> <x> <y> <z>"));
            return;
        }
        const FIntVector Cell(FCString::Atoi(*Args[1]), FCString::Atoi(*Args[2]), FCString::Atoi(*Args[3]));
        if (Net->RequestClaimCell(Args[0], Cell) == 0)
        {
            UE_LOG(LogNexusNet, Warning, TEXT("not connected to a realm server"));
        }
    }));
} // namespace

void UNexusNetSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);

    FString Address;
    int64 Player = 0;
    if (ParseCommandLine(FCommandLine::Get(), Address, Player))
    {
        ConnectDev(Address, Player ? Player : FMath::RandRange(1000, 1000000));
    }
}

bool UNexusNetSubsystem::ParseCommandLine(const TCHAR* CommandLine, FString& OutAddress, int64& OutPlayer)
{
    OutPlayer = 0;
    FParse::Value(CommandLine, TEXT("NexusPlayer="), OutPlayer);
    return FParse::Value(CommandLine, TEXT("NexusServer="), OutAddress);
}

void UNexusNetSubsystem::Deinitialize()
{
    DropClient();
    StopLocalServer();
    Super::Deinitialize();
}

bool UNexusNetSubsystem::StartLocalServer(const FString& RealmName, int32 Port)
{
    if (IsLocalServerRunning())
    {
        return true;
    }
    const FString Root = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("..")));
    const FString Exe = FPaths::Combine(Root, TEXT("target/release/nexus_server.exe"));
    const FString Worldgen = FPaths::Combine(Root, TEXT("core/nexus_server/realms"), RealmName + TEXT(".worldgen.json"));
    if (!FPaths::FileExists(Exe) || !FPaths::FileExists(Worldgen))
    {
        UE_LOG(LogNexusNet, Warning, TEXT("no local %s server: %s or %s is missing (run build.bat)"), *RealmName, *Exe,
               *Worldgen);
        return false;
    }
    const FString Args = FString::Printf(TEXT("--realm %s --port %d --dev --no-save --worldgen-file \"%s\""), *RealmName,
                                         Port, *Worldgen);
    LocalServer = FPlatformProcess::CreateProc(*Exe, *Args, false, true, true, nullptr, 0, nullptr, nullptr);
    if (!LocalServer.IsValid())
    {
        UE_LOG(LogNexusNet, Warning, TEXT("the local %s server would not start: %s %s"), *RealmName, *Exe, *Args);
        return false;
    }
    UE_LOG(LogNexusNet, Log, TEXT("started a local %s server on port %d"), *RealmName, Port);
    return true;
}

void UNexusNetSubsystem::StopLocalServer()
{
    if (LocalServer.IsValid())
    {
        FPlatformProcess::TerminateProc(LocalServer, true);
        FPlatformProcess::CloseProc(LocalServer);
        LocalServer.Reset();
        UE_LOG(LogNexusNet, Log, TEXT("stopped the local server"));
    }
}

bool UNexusNetSubsystem::IsLocalServerRunning()
{
    return LocalServer.IsValid() && FPlatformProcess::IsProcRunning(LocalServer);
}

void UNexusNetSubsystem::DropClient()
{
    // Health is this client's again, as it is now; the land stays as built.
    if (UNexusHealthComponent* Health = LocalHealth())
    {
        Health->EndServerHealth();
    }
    LayoutSeed = 0;
    PendingHarm = 0.f;
    RemoveRemotePlayers();
    RemoveRemoteNpcs();
    ReleaseZones();
    if (Client)
    {
        nexus_net_client_destroy(Client); // says goodbye to the server
        Client = nullptr;
    }
}

bool UNexusNetSubsystem::ConnectDev(const FString& Address, int64 InPlayerId)
{
    TArray<uint8> Ticket;
    Ticket.SetNumUninitialized(NEXUS_NET_TICKET_BYTES);
    const size_t Len = nexus_net_dev_ticket(static_cast<uint64_t>(InPlayerId), TCHAR_TO_UTF8(*Address), Ticket.GetData(),
                                            Ticket.Num());
    if (Len == 0)
    {
        UE_LOG(LogNexusNet, Warning, TEXT("can't make a ticket for '%s': expected ip:port"), *Address);
        return false;
    }
    Ticket.SetNum(static_cast<int32>(Len));
    UE_LOG(LogNexusNet, Log, TEXT("connecting to %s as player %lld (development ticket)"), *Address, InPlayerId);
    return ConnectWithTicket(Ticket);
}

bool UNexusNetSubsystem::ConnectWithTicket(const TArray<uint8>& Ticket)
{
    DropClient();
    PlayerId = 0;
    Realm.Reset();
    DisconnectReason.Reset();
    Results.Reset();
    KnownOwners.Reset();
    ReportedPosition.Reset();
    SinceMove = 0.f;
    CorrectionCount = 0;
    SentLook.Reset();
    TerrainRequests.Reset();
    SyncRequests.Reset();
    HitRequests.Reset();
    LastJumpCount = 0;
    Client = nexus_net_client_connect(Ticket.GetData(), Ticket.Num());
    if (!Client)
    {
        DisconnectReason = TEXT("unreadable ticket");
        UE_LOG(LogNexusNet, Warning, TEXT("can't connect: %s"), *DisconnectReason);
    }
    return Client != nullptr;
}

void UNexusNetSubsystem::Disconnect()
{
    if (Client)
    {
        DropClient();
        DisconnectReason = TEXT("left");
        OnDisconnected.Broadcast(DisconnectReason);
    }
}

ENexusNetState UNexusNetSubsystem::GetState() const
{
    switch (Client ? nexus_net_client_state(Client) : NEXUS_NET_DISCONNECTED)
    {
    case NEXUS_NET_CONNECTED:
        return ENexusNetState::Connected;
    case NEXUS_NET_CONNECTING:
        return ENexusNetState::Connecting;
    default:
        return ENexusNetState::Offline;
    }
}

int32 UNexusNetSubsystem::RequestClaimCell(const FString& Zone, FIntVector Cell)
{
    if (GetState() != ENexusNetState::Connected)
    {
        return 0;
    }
    uint8 Bytes[256];
    const size_t Len = nexus_net_encode_claim_cell(TCHAR_TO_UTF8(*Zone), Cell.X, Cell.Y, Cell.Z, Bytes, sizeof(Bytes));
    const int32 Id = Len ? static_cast<int32>(nexus_net_send_request(Client, Bytes, Len)) : 0;
    if (Id)
    {
        FNexusClaimResult& Pending = Results.Add(Id);
        Pending.RequestId = Id;
    }
    return Id;
}

int32 UNexusNetSubsystem::RequestNpcHit(int64 Instance, float Damage, float RangeCm, ENexusDamageType Type,
                                        FVector HitLocation)
{
    if (GetState() != ENexusNetState::Connected)
    {
        return 0;
    }
    static_assert(static_cast<uint32>(ENexusDamageType::Radiation) == NEXUS_NET_DAMAGE_RADIATION,
                  "ENexusDamageType must match NEXUS_NET_DAMAGE_*");
    uint8 Bytes[64];
    const size_t Len = nexus_net_encode_resolve_hit(static_cast<uint64_t>(Instance), Damage, RangeCm,
                                                     static_cast<uint32_t>(Type), Bytes, sizeof(Bytes));
    const int32 Id = Len ? static_cast<int32>(nexus_net_send_request(Client, Bytes, Len)) : 0;
    if (Id)
    {
        HitRequests.Add(Id, FPendingHit{Instance, HitLocation});
    }
    return Id;
}

UNexusHealthComponent* UNexusNetSubsystem::LocalHealth() const
{
    const APawn* Pawn = LocalPawn();
    return Pawn ? Pawn->FindComponentByClass<UNexusHealthComponent>() : nullptr;
}

void UNexusNetSubsystem::ReportSelfHarm(float Amount)
{
    if (Amount > 0.f && FMath::IsFinite(Amount) && GetState() == ENexusNetState::Connected)
    {
        PendingHarm += Amount;
    }
}

void UNexusNetSubsystem::SendSelfHarm(float DeltaTime)
{
    SinceHarmSent += DeltaTime;
    // Burns come every frame: a few requests a second are plenty.
    if (PendingHarm <= 0.f || SinceHarmSent < 0.25f)
    {
        return;
    }
    uint8 Bytes[32];
    if (const size_t Len = nexus_net_encode_harm_self(PendingHarm, Bytes, sizeof(Bytes)))
    {
        nexus_net_send_request(Client, Bytes, Len);
    }
    PendingHarm = 0.f;
    SinceHarmSent = 0.f;
}

void UNexusNetSubsystem::NpcAttacked(int64 Instance, int64 TargetPlayer, float Damage)
{
    // The target's id comes truncated to 32 bits (NexusNetFFI.h).
    const AActor* Target = nullptr;
    if (static_cast<int32>(TargetPlayer) == static_cast<int32>(PlayerId))
    {
        TargetPlayer = PlayerId;
        Target = LocalPawn();
    }
    else
    {
        for (const TPair<int64, TWeakObjectPtr<ANexusRemotePlayer>>& Each : RemotePlayers)
        {
            if (static_cast<int32>(Each.Key) == static_cast<int32>(TargetPlayer))
            {
                TargetPlayer = Each.Key;
                Target = Each.Value.Get();
                break;
            }
        }
    }
    if (ANexusRemoteNpc* Npc = FindRemoteNpc(Instance))
    {
        Npc->PlayAttack(Target);
    }
    OnNpcAttacked.Broadcast(Instance, TargetPlayer, Damage);
}

FNexusClaimResult UNexusNetSubsystem::GetClaimResult(int32 RequestId) const
{
    const FNexusClaimResult* Found = Results.Find(RequestId);
    return Found ? *Found : FNexusClaimResult();
}

FString UNexusNetSubsystem::CellKey(const FString& Zone, FIntVector Cell)
{
    return FString::Printf(TEXT("%s|%d|%d|%d"), *Zone, Cell.X, Cell.Y, Cell.Z);
}

int64 UNexusNetSubsystem::GetKnownOwner(const FString& Zone, FIntVector Cell) const
{
    const int64* Owner = KnownOwners.Find(CellKey(Zone, Cell));
    return Owner ? *Owner : 0;
}

int32 UNexusNetSubsystem::RequestTerrainEdit(ANexusSandboxZone* Zone, FVector WorldLocation, float Radius, bool bAdd)
{
    if (GetState() != ENexusNetState::Connected || !Zone || !Zone->IsServerOwned())
    {
        return 0;
    }
    const FVector Local = Zone->ToZoneLocal(WorldLocation);
    const double Scale = FMath::Max(Zone->GetActorScale3D().GetAbsMax(), UE_KINDA_SMALL_NUMBER);
    uint8 Bytes[256];
    const size_t Len = nexus_net_encode_edit_terrain(TCHAR_TO_UTF8(*Zone->PersistenceId), float(Local.X),
                                                     float(Local.Y), float(Local.Z), float(Radius / Scale),
                                                     bAdd ? 1u : 0u, Bytes, sizeof(Bytes));
    const int32 Id = Len ? static_cast<int32>(nexus_net_send_request(Client, Bytes, Len)) : 0;
    if (Id)
    {
        TerrainRequests.Add(Id);
    }
    return Id;
}

int32 UNexusNetSubsystem::GetSyncedEditCount(const FString& ZoneId) const
{
    const ANexusSandboxZone* Zone = SyncedZone(ZoneId);
    return Zone ? Zone->GetEditCount() : -1;
}

ANexusSandboxZone* UNexusNetSubsystem::SyncedZone(const FString& ZoneId) const
{
    const TWeakObjectPtr<ANexusSandboxZone>* Found = Zones.Find(ZoneId);
    return Found ? Found->Get() : nullptr;
}

void UNexusNetSubsystem::SyncZones()
{
    UWorld* World = GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr;
    if (!Client || !World || ZonesWorld.Get() == World)
    {
        return;
    }
    ReleaseZones(); // another level: its zones are new
    ZonesWorld = World;
    for (TActorIterator<ANexusSandboxZone> It(World); It; ++It)
    {
        ANexusSandboxZone* Zone = *It;
        if (Zone->PersistenceId.IsEmpty() || Zones.Contains(Zone->PersistenceId))
        {
            continue; // throwaway zones stay local
        }
        uint8 Bytes[256];
        const size_t Len = nexus_net_encode_sync_zone(TCHAR_TO_UTF8(*Zone->PersistenceId), Bytes, sizeof(Bytes));
        const int32 Id = Len ? static_cast<int32>(nexus_net_send_request(Client, Bytes, Len)) : 0;
        if (Id)
        {
            Zone->BeginServerSync();
            Zones.Add(Zone->PersistenceId, Zone);
            SyncRequests.Add(Id, Zone->PersistenceId);
        }
    }
}

void UNexusNetSubsystem::ReleaseZones()
{
    for (const auto& [Id, Zone] : Zones)
    {
        ANexusSandboxZone* Z = Zone.Get();
        const UWorld* World = Z ? Z->GetWorld() : nullptr;
        if (Z && World && !World->bIsTearingDown && Z->HasActorBegunPlay() && !Z->IsActorBeingDestroyed())
        {
            Z->EndServerSync();
        }
    }
    Zones.Reset();
    ZonesWorld.Reset();
}

void UNexusNetSubsystem::RecordInput(float DeltaTime)
{
    const ACharacter* Char = Cast<ACharacter>(LocalPawn());
    const UWorld* World = Char ? Char->GetWorld() : nullptr;
    const UCharacterMovementComponent* Move = Char ? Char->GetCharacterMovement() : nullptr;
    if (!Client || !Move || !World || World->IsPaused())
    {
        return; // the character didn't move this frame
    }
    // What the character was asked to do this frame, as the mover takes it:
    // the acceleration it used, as a share of the most it may have.
    FVector Dir = FVector::ZeroVector;
    if (Move->GetMaxAcceleration() > 0.f)
    {
        Dir = Move->GetCurrentAcceleration() / Move->GetMaxAcceleration();
    }
    const bool bJumped = Char->JumpCurrentCount > LastJumpCount;
    LastJumpCount = Char->JumpCurrentCount;
    nexus_net_record_input(Client, float(Dir.X), float(Dir.Y), World->GetDeltaSeconds(), bJumped ? 1u : 0u);
}

bool UNexusNetSubsystem::GetReportedPosition(FVector& OutPosition) const
{
    OutPosition = ReportedPosition.Get(FVector::ZeroVector);
    return ReportedPosition.IsSet();
}

APawn* UNexusNetSubsystem::LocalPawn() const
{
    const UGameInstance* GI = GetGameInstance();
    const APlayerController* PC = GI ? GI->GetFirstLocalPlayerController() : nullptr;
    return PC ? PC->GetPawn() : nullptr;
}

void UNexusNetSubsystem::SendMove(float DeltaTime, bool bForce)
{
    SinceMove += DeltaTime;
    if (!Client || (!bForce && SinceMove < 1.f / FMath::Max(MoveRate, 1.f)))
    {
        return;
    }
    const APawn* Pawn = LocalPawn();
    if (!Pawn)
    {
        return; // nothing to report (yet): try again next tick
    }
    const FVector P = Pawn->GetActorLocation();
    const FVector V = Pawn->GetVelocity();
    const ACharacter* Char = Cast<ACharacter>(Pawn);
    const bool bAirborne = Char && Char->GetCharacterMovement() && Char->GetCharacterMovement()->IsFalling();
    const NexusNetMove Move{
        {float(P.X), float(P.Y), float(P.Z)},
        {float(V.X), float(V.Y), float(V.Z)},
        float(Pawn->GetActorRotation().Yaw),
        bAirborne ? uint32(NEXUS_NET_MOVE_AIRBORNE) : 0u,
    };
    if (nexus_net_send_move(Client, &Move) != 0)
    {
        ReportedPosition = P;
        SinceMove = 0.f;
    }
}

void UNexusNetSubsystem::SendLookIfChanged()
{
    const APawn* Pawn = LocalPawn();
    const UNexusAvatarComponent* Avatar = Pawn ? Pawn->FindComponentByClass<UNexusAvatarComponent>() : nullptr;
    if (!Client || !Avatar)
    {
        return;
    }
    TArray<uint8> Block = Avatar->GetAppearance().ToBlock();
    if (Block == SentLook)
    {
        return;
    }
    uint8 Bytes[512];
    const size_t Len = nexus_net_encode_set_look(Block.GetData(), Block.Num(), Bytes, sizeof(Bytes));
    if (Len && nexus_net_send_request(Client, Bytes, Len) != 0)
    {
        SentLook = MoveTemp(Block);
        UE_LOG(LogNexusNet, Verbose, TEXT("sent our look"));
    }
}

void UNexusNetSubsystem::ApplyCorrection(const FVector& Location, const FVector& Velocity, bool bAirborne)
{
    ++CorrectionCount;
    FVector Target = Location;
    if (APawn* Pawn = LocalPawn())
    {
        // Keep whatever was moved since the last report (at most a frame).
        if (ReportedPosition.IsSet())
        {
            Target += Pawn->GetActorLocation() - ReportedPosition.GetValue();
        }
        Pawn->SetActorLocation(Target, false, nullptr, ETeleportType::TeleportPhysics);
        // And moving as the server has it, so the two carry on alike.
        if (UCharacterMovementComponent* Move =
                Cast<ACharacter>(Pawn) ? Cast<ACharacter>(Pawn)->GetCharacterMovement() : nullptr)
        {
            Move->Velocity = Velocity;
            Move->SetMovementMode(bAirborne ? MOVE_Falling : MOVE_Walking);
        }
        ReportedPosition = Target;
    }
    UE_LOG(LogNexusNet, Log, TEXT("the server corrected our position to %s"), *Target.ToString());
    OnCorrected.Broadcast(Target);
}

TArray<ANexusRemotePlayer*> UNexusNetSubsystem::GetRemotePlayers() const
{
    TArray<ANexusRemotePlayer*> Out;
    for (const auto& [Id, Actor] : RemotePlayers)
    {
        if (Actor.IsValid())
        {
            Out.Add(Actor.Get());
        }
    }
    return Out;
}

ANexusRemotePlayer* UNexusNetSubsystem::FindRemotePlayer(int64 Player) const
{
    const TWeakObjectPtr<ANexusRemotePlayer>* Found = RemotePlayers.Find(Player);
    return Found ? Found->Get() : nullptr;
}

void UNexusNetSubsystem::SyncRemotePlayers()
{
    UWorld* World = GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr;
    if (!Client || !World)
    {
        return;
    }
    constexpr size_t Cap = 256;
    TArray<NexusNetRemotePlayer> Seen;
    Seen.SetNumUninitialized(Cap);
    const size_t Count = FMath::Min(nexus_net_remote_players(Client, Seen.GetData(), Cap), Cap);
    Seen.SetNum(static_cast<int32>(Count));

    TSet<int64> Present;
    for (const NexusNetRemotePlayer& R : Seen)
    {
        const int64 Id = static_cast<int64>(R.player);
        Present.Add(Id);
        const FVector Location(R.state.pos[0], R.state.pos[1], R.state.pos[2]);
        const FVector Velocity(R.state.vel[0], R.state.vel[1], R.state.vel[2]);
        const bool bAirborne = (R.state.flags & NEXUS_NET_MOVE_AIRBORNE) != 0;
        TWeakObjectPtr<ANexusRemotePlayer>& Slot = RemotePlayers.FindOrAdd(Id);
        if (!Slot.IsValid()) // new, or its world went away (travel)
        {
            const FTransform At(FRotator(0.0, R.state.yaw, 0.0), Location);
            ANexusRemotePlayer* Actor = World->SpawnActorDeferred<ANexusRemotePlayer>(
                ANexusRemotePlayer::StaticClass(), At, nullptr, nullptr,
                ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
            if (!Actor)
            {
                continue;
            }
            Actor->PlayerId = Id;
            Actor->CopyLookFrom(Cast<ACharacter>(LocalPawn()));
            Actor->FinishSpawning(At);
            Slot = Actor;
            UE_LOG(LogNexusNet, Log, TEXT("player %lld came into range"), Id);
            OnRemotePlayerAppeared.Broadcast(Actor);
        }
        Slot->ApplyState(Location, Velocity, R.state.yaw, bAirborne);
        if (R.look != Slot->GetAppliedLook())
        {
            uint8 Block[512];
            const size_t Len = R.look ? nexus_net_look(Client, R.look, Block, sizeof(Block)) : 0;
            if (Len) // else not here yet: try again next frame
            {
                UE_CLOG(!Slot->ApplyLook(R.look, TConstArrayView<uint8>(Block, static_cast<int32>(Len))), LogNexusNet,
                        Warning, TEXT("player %lld's look can't be read"), Id);
            }
        }
    }

    for (auto It = RemotePlayers.CreateIterator(); It; ++It)
    {
        if (!Present.Contains(It.Key()))
        {
            if (ANexusRemotePlayer* Actor = It.Value().Get())
            {
                UE_LOG(LogNexusNet, Log, TEXT("player %lld left range"), It.Key());
                OnRemotePlayerLeft.Broadcast(Actor);
                Actor->Destroy();
            }
            It.RemoveCurrent();
        }
    }
}

void UNexusNetSubsystem::RemoveRemotePlayers()
{
    for (const auto& [Id, Actor] : RemotePlayers)
    {
        if (Actor.IsValid())
        {
            OnRemotePlayerLeft.Broadcast(Actor.Get());
            Actor->Destroy();
        }
    }
    RemotePlayers.Reset();
}

const FNexusNpcLook* UNexusNetSubsystem::FindNpcLook(int32 EnemyId) const
{
    return NpcLooks.FindByPredicate([EnemyId](const FNexusNpcLook& L) { return L.EnemyId == EnemyId; });
}

TArray<ANexusRemoteNpc*> UNexusNetSubsystem::GetRemoteNpcs() const
{
    TArray<ANexusRemoteNpc*> Out;
    for (const auto& [Id, Actor] : RemoteNpcs)
    {
        if (Actor.IsValid())
        {
            Out.Add(Actor.Get());
        }
    }
    return Out;
}

ANexusRemoteNpc* UNexusNetSubsystem::FindRemoteNpc(int64 Instance) const
{
    const TWeakObjectPtr<ANexusRemoteNpc>* Found = RemoteNpcs.Find(Instance);
    return Found ? Found->Get() : nullptr;
}

void UNexusNetSubsystem::SyncRemoteNpcs()
{
    UWorld* World = GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr;
    if (!Client || !World)
    {
        return;
    }
    constexpr size_t Cap = 256;
    TArray<NexusNetNpc> Seen;
    Seen.SetNumUninitialized(Cap);
    const size_t Count = FMath::Min(nexus_net_remote_npcs(Client, Seen.GetData(), Cap), Cap);
    Seen.SetNum(static_cast<int32>(Count));

    TSet<int64> Present;
    for (const NexusNetNpc& N : Seen)
    {
        const int64 Id = static_cast<int64>(N.instance);
        Present.Add(Id);
        if (DeadNpcs.Contains(Id))
        {
            continue; // playing its death; the snapshot hasn't caught up yet
        }
        const FVector Location(N.pos[0], N.pos[1], N.pos[2]);
        TWeakObjectPtr<ANexusRemoteNpc>& Slot = RemoteNpcs.FindOrAdd(Id);
        if (!Slot.IsValid()) // new, or its world went away (travel)
        {
            const FTransform At(Location);
            ANexusRemoteNpc* Actor = World->SpawnActorDeferred<ANexusRemoteNpc>(
                ANexusRemoteNpc::StaticClass(), At, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
            if (!Actor)
            {
                continue;
            }
            Actor->InstanceId = Id;
            Actor->EnemyId = static_cast<int32>(N.enemy_id);
            Actor->FinishSpawning(At);
            Actor->ApplyLook(FindNpcLook(Actor->EnemyId));
            Slot = Actor;
            UE_LOG(LogNexusNet, Log, TEXT("NPC %lld (enemy %u) came into range"), Id, N.enemy_id);
        }
        Slot->ApplyState(Location, N.health_fraction);
    }

    // A dead NPC the server has stopped listing may come back later as a respawn.
    for (auto It = DeadNpcs.CreateIterator(); It; ++It)
    {
        if (!Present.Contains(*It))
        {
            It.RemoveCurrent();
        }
    }
    for (auto It = RemoteNpcs.CreateIterator(); It; ++It)
    {
        if (!Present.Contains(It.Key()))
        {
            if (ANexusRemoteNpc* Actor = It.Value().Get())
            {
                UE_LOG(LogNexusNet, Log, TEXT("NPC %lld left range"), It.Key());
                Actor->Destroy();
            }
            It.RemoveCurrent();
        }
    }
}

void UNexusNetSubsystem::NpcKilled(int64 Instance)
{
    UE_LOG(LogNexusNet, Log, TEXT("NPC %lld died"), Instance);
    DeadNpcs.Add(Instance);
    TWeakObjectPtr<ANexusRemoteNpc> Actor;
    if (RemoteNpcs.RemoveAndCopyValue(Instance, Actor) && Actor.IsValid())
    {
        Actor->PlayDeath(); // destroys itself when done
    }
}

void UNexusNetSubsystem::RemoveRemoteNpcs()
{
    for (const auto& [Id, Actor] : RemoteNpcs)
    {
        if (Actor.IsValid())
        {
            Actor->Destroy();
        }
    }
    RemoteNpcs.Reset();
    DeadNpcs.Reset();
}

TStatId UNexusNetSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UNexusNetSubsystem, STATGROUP_Tickables);
}

void UNexusNetSubsystem::Tick(float DeltaTime)
{
    NexusNetEvent Events[32];
    float Dt = DeltaTime;
    TSet<TWeakObjectPtr<ANexusSandboxZone>> Edited;
    for (;;)
    {
        if (!Client)
        {
            return; // a handler disconnected us
        }
        const size_t Count = nexus_net_poll_events(Client, Dt, Events, UE_ARRAY_COUNT(Events));
        Dt = 0.f; // only the first poll advances time
        for (size_t i = 0; i < Count; ++i)
        {
            const NexusNetEvent& E = Events[i];
            switch (E.kind)
            {
            case NEXUS_NET_EVENT_CONNECTED:
                PlayerId = static_cast<int64>(E.player);
                Realm = EventText(E);
                LayoutSeed = static_cast<int32>(E.code);
                UE_LOG(LogNexusNet, Log, TEXT("connected to %s as player %lld (land seed %d)"), *Realm, PlayerId, LayoutSeed);
                SendMove(0.f, /*bForce=*/true); // so the server can tell us what's near at once
                OnConnected.Broadcast(PlayerId, Realm);
                break;
            case NEXUS_NET_EVENT_DISCONNECTED:
                DisconnectReason = EventText(E);
                UE_LOG(LogNexusNet, Log, TEXT("disconnected: %s"), *DisconnectReason);
                DropClient();
                OnDisconnected.Broadcast(DisconnectReason);
                return;
            case NEXUS_NET_EVENT_REFUSED:
                if (FPendingHit Pending; HitRequests.RemoveAndCopyValue(static_cast<int32>(E.request_id), Pending))
                {
                    UE_LOG(LogNexusNet, Log, TEXT("hit on NPC %lld refused: %s"), Pending.Instance, *EventText(E));
                    OnNpcHitRefused.Broadcast(Pending.Instance, EventText(E));
                    break;
                }
                if (TerrainRequests.Remove(static_cast<int32>(E.request_id)))
                {
                    UE_LOG(LogNexusNet, Log, TEXT("terrain edit refused: %s"), *EventText(E));
                    OnTerrainEditRefused.Broadcast(static_cast<int32>(E.request_id), EventText(E));
                    break;
                }
                if (FString ZoneId; SyncRequests.RemoveAndCopyValue(static_cast<int32>(E.request_id), ZoneId))
                {
                    // The server doesn't hold this zone: it stays local.
                    UE_LOG(LogNexusNet, Log, TEXT("the server doesn't hold %s (%s): it stays local"), *ZoneId,
                           *EventText(E));
                    if (ANexusSandboxZone* Zone = SyncedZone(ZoneId))
                    {
                        Zone->EndServerSync();
                    }
                    Zones.Remove(ZoneId);
                    break;
                }
                [[fallthrough]];
            case NEXUS_NET_EVENT_CLAIM_RESULT:
            {
                FNexusClaimResult& R = Results.FindOrAdd(static_cast<int32>(E.request_id));
                R.RequestId = static_cast<int32>(E.request_id);
                R.Owner = static_cast<int64>(E.player);
                if (E.kind == NEXUS_NET_EVENT_REFUSED)
                {
                    R.Outcome = ENexusClaimOutcome::Refused;
                    R.Reason = EventText(E);
                }
                else
                {
                    R.Outcome = E.code == NEXUS_NET_CLAIM_GRANTED         ? ENexusClaimOutcome::Granted
                                : E.code == NEXUS_NET_CLAIM_ALREADY_YOURS ? ENexusClaimOutcome::AlreadyYours
                                                                          : ENexusClaimOutcome::ClaimedByOther;
                }
                UE_LOG(LogNexusNet, Log, TEXT("claim request %d: %s %s"), R.RequestId,
                       *UEnum::GetValueAsString(R.Outcome), *R.Reason);
                OnClaimAnswered.Broadcast(R);
                break;
            }
            case NEXUS_NET_EVENT_OK:
                TerrainRequests.Remove(static_cast<int32>(E.request_id));
                SyncRequests.Remove(static_cast<int32>(E.request_id));
                break;
            case NEXUS_NET_EVENT_ZONE_RESET:
                if (ANexusSandboxZone* Zone = SyncedZone(EventText(E)))
                {
                    Zone->ResetForServer();
                    Edited.Add(Zone);
                }
                break;
            case NEXUS_NET_EVENT_TERRAIN_EDITED:
                if (ANexusSandboxZone* Zone = SyncedZone(EventText(E)))
                {
                    if (Zone->ApplyServerEdit(E.cell[0], FVector(E.pos[0], E.pos[1], E.pos[2]), E.value, E.code != 0))
                    {
                        Edited.Add(Zone);
                    }
                }
                break;
            case NEXUS_NET_EVENT_CORRECTED:
                ApplyCorrection(FVector(E.pos[0], E.pos[1], E.pos[2]), FVector(E.vel[0], E.vel[1], E.vel[2]),
                                E.code != 0);
                break;
            case NEXUS_NET_EVENT_HIT_RESOLVED:
                if (FPendingHit Pending; HitRequests.RemoveAndCopyValue(static_cast<int32>(E.request_id), Pending))
                {
                    const bool bKilled = E.code == 1;
                    UE_LOG(LogNexusNet, Log, TEXT("hit NPC %lld for %.1f (%.1f left)%s"), Pending.Instance, E.value,
                           E.vel[0], bKilled ? TEXT(": killed") : TEXT(""));
                    OnNpcHit.Broadcast(Pending.Instance, E.value, E.vel[0], bKilled, Pending.Location);
                }
                break;
            case NEXUS_NET_EVENT_NPC_KILLED:
                NpcKilled(static_cast<int64>(E.player)); // player: the NPC instance id
                break;
            case NEXUS_NET_EVENT_NPC_ATTACKED:
                NpcAttacked(static_cast<int64>(E.player), static_cast<int64>(E.cell[1]), E.value);
                break;
            case NEXUS_NET_EVENT_PLAYER_HEALTH:
                if (UNexusHealthComponent* Health = LocalHealth())
                {
                    Health->ApplyServerHealth(E.value, E.vel[0]);
                }
                break;
            case NEXUS_NET_EVENT_PLAYER_FELL:
                ++FallCount;
                PendingHarm = 0.f;
                UE_LOG(LogNexusNet, Log, TEXT("the server says player %lld fell"), PlayerId);
                if (UNexusHealthComponent* Health = LocalHealth())
                {
                    Health->ServerFell();
                }
                SendMove(0.f, /*bForce=*/true); // where they woke: the server takes it as it is
                break;
            case NEXUS_NET_EVENT_CELL_CLAIMED:
            {
                const FString Zone = EventText(E);
                const FIntVector Cell(E.cell[0], E.cell[1], E.cell[2]);
                KnownOwners.Add(CellKey(Zone, Cell), static_cast<int64>(E.player));
                OnCellClaimed.Broadcast(Zone, Cell, static_cast<int64>(E.player));
                break;
            }
            default:
                break;
            }
        }
        if (Count < UE_ARRAY_COUNT(Events))
        {
            break;
        }
    }
    // Re-mesh each edited zone once, however many edits arrived.
    for (const TWeakObjectPtr<ANexusSandboxZone>& Zone : Edited)
    {
        if (Zone.IsValid())
        {
            Zone->FlushServerEdits();
            OnZoneEdited.Broadcast(Zone.Get());
        }
    }
    if (GetState() == ENexusNetState::Connected)
    {
        SyncZones();
        RecordInput(DeltaTime);
        SendMove(DeltaTime, /*bForce=*/false);
        SendLookIfChanged();
        SendSelfHarm(DeltaTime);
        SyncRemotePlayers();
        SyncRemoteNpcs();
    }
}
