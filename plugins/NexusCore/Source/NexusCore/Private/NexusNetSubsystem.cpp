#include "NexusNetSubsystem.h"

#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NexusAvatarComponent.h"
#include "NexusNetFFI.h"
#include "NexusRemotePlayer.h"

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
    Super::Deinitialize();
}

void UNexusNetSubsystem::DropClient()
{
    RemoveRemotePlayers();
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

void UNexusNetSubsystem::ApplyCorrection(const FVector& Location)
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

TStatId UNexusNetSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UNexusNetSubsystem, STATGROUP_Tickables);
}

void UNexusNetSubsystem::Tick(float DeltaTime)
{
    NexusNetEvent Events[32];
    float Dt = DeltaTime;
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
                UE_LOG(LogNexusNet, Log, TEXT("connected to %s as player %lld"), *Realm, PlayerId);
                SendMove(0.f, /*bForce=*/true); // so the server can tell us what's near at once
                OnConnected.Broadcast(PlayerId, Realm);
                break;
            case NEXUS_NET_EVENT_DISCONNECTED:
                DisconnectReason = EventText(E);
                UE_LOG(LogNexusNet, Log, TEXT("disconnected: %s"), *DisconnectReason);
                DropClient();
                OnDisconnected.Broadcast(DisconnectReason);
                return;
            case NEXUS_NET_EVENT_CLAIM_RESULT:
            case NEXUS_NET_EVENT_REFUSED:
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
                break;
            case NEXUS_NET_EVENT_CORRECTED:
                ApplyCorrection(FVector(E.pos[0], E.pos[1], E.pos[2]));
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
    if (GetState() == ENexusNetState::Connected)
    {
        SendMove(DeltaTime, /*bForce=*/false);
        SendLookIfChanged();
        SyncRemotePlayers();
    }
}
