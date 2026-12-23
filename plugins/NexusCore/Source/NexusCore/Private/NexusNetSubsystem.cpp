#include "NexusNetSubsystem.h"

#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NexusNetFFI.h"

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

    // -NexusServer=127.0.0.1:5000 [-NexusPlayer=1001]: connect on start-up (development tickets).
    FString Address;
    if (FParse::Value(FCommandLine::Get(), TEXT("NexusServer="), Address))
    {
        int64 Player = FMath::RandRange(1000, 1000000);
        FParse::Value(FCommandLine::Get(), TEXT("NexusPlayer="), Player);
        ConnectDev(Address, Player);
    }
}

void UNexusNetSubsystem::Deinitialize()
{
    DropClient();
    Super::Deinitialize();
}

void UNexusNetSubsystem::DropClient()
{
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
    SincePosition = 0.f;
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

void UNexusNetSubsystem::ReportPosition(float DeltaTime, bool bForce)
{
    SincePosition += DeltaTime;
    if (!Client || (!bForce && SincePosition < PositionInterval))
    {
        return;
    }
    const UGameInstance* GI = GetGameInstance();
    const APlayerController* PC = GI ? GI->GetFirstLocalPlayerController() : nullptr;
    const APawn* Pawn = PC ? PC->GetPawn() : nullptr;
    if (!Pawn)
    {
        return; // nothing to report (yet): try again next tick
    }
    const FVector P = Pawn->GetActorLocation();
    if (nexus_net_send_position(Client, P.X, P.Y, P.Z))
    {
        ReportedPosition = P;
        SincePosition = 0.f;
    }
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
                ReportPosition(0.f, /*bForce=*/true); // so the server can tell us what's near at once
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
        ReportPosition(DeltaTime, /*bForce=*/false);
    }
}
