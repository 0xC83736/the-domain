#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "NexusNetSubsystem.generated.h"

struct NexusNetClient;
class ANexusRemotePlayer;

DECLARE_LOG_CATEGORY_EXTERN(LogNexusNet, Log, All);

UENUM(BlueprintType)
enum class ENexusNetState : uint8
{
    Offline,
    Connecting,
    Connected,
};

UENUM(BlueprintType)
enum class ENexusClaimOutcome : uint8
{
    /** Waiting for the server. */
    Pending,
    Granted,
    AlreadyYours,
    ClaimedByOther,
    /** The server can't serve the request (e.g. no such zone in this realm). */
    Refused,
};

/** The server's answer to one request. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusClaimResult
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category = "Nexus|Net")
    int32 RequestId = 0;

    UPROPERTY(BlueprintReadOnly, Category = "Nexus|Net")
    ENexusClaimOutcome Outcome = ENexusClaimOutcome::Pending;

    /** ClaimedByOther: who holds the cell. */
    UPROPERTY(BlueprintReadOnly, Category = "Nexus|Net")
    int64 Owner = 0;

    /** Refused: why. */
    UPROPERTY(BlueprintReadOnly, Category = "Nexus|Net")
    FString Reason;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FNexusNetConnected, int64, PlayerId, const FString&, Realm);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FNexusNetDisconnected, const FString&, Reason);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FNexusNetClaimAnswered, const FNexusClaimResult&, Result);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FNexusNetCorrected, FVector, Location);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FNexusNetRemotePlayerChanged, ANexusRemotePlayer*, Player);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FNexusNetCellClaimed, const FString&, Zone, FIntVector, Cell, int64,
                                               Owner);

/**
 * UNexusNetSubsystem
 *
 * The game's connection to a realm server (nexus_server, ADR-008), through
 * the Rust nexus_net library. The server is the authority: the game sends
 * requests and shows what the server answers and pushes, never deciding
 * the outcome itself.
 *
 * Connecting: there is no gateway yet, so only development tickets exist.
 * Start a server with `nexus_server --dev`, then either launch the game with
 * -NexusServer=127.0.0.1:5000 (and optionally -NexusPlayer=<id>), or use
 * the console: nexus.Connect 127.0.0.1:5000, nexus.Claim Regolith.DigSite 1 0 2,
 * nexus.Disconnect.
 *
 * While connected it reports the local pawn's movement every frame (up to
 * MoveRate a second). The server checks each move and corrects impossible
 * ones, and the subsystem puts the pawn where the correction says
 * (ADR-010). The server only tells a player about what happens near them
 * (area of interest, ADR-009), including the other players: each one in
 * range is shown as an ANexusRemotePlayer, interpolated between snapshots,
 * wearing their own avatar. The local pawn's avatar is sent whenever it
 * changes (ADR-011).
 *
 * Ticks while the game is paused, so the connection survives the pause menu.
 */
UCLASS()
class NEXUSCORE_API UNexusNetSubsystem : public UGameInstanceSubsystem, public FTickableGameObject
{
    GENERATED_BODY()

public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;

    /**
     * DEVELOPMENT ONLY. Connects to a server started with --dev as PlayerId,
     * minting a ticket with the public development key. Drops any current
     * connection first. Returns false if Address isn't "ip:port".
     */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Net")
    bool ConnectDev(const FString& Address, int64 PlayerId);

    /**
     * Reads -NexusServer=<ip:port> and -NexusPlayer=<id> (0 if absent) from a
     * command line. True if it names a server.
     */
    static bool ParseCommandLine(const TCHAR* CommandLine, FString& OutAddress, int64& OutPlayer);

    /** Connects with a ticket from the gateway. Drops any current connection first. */
    bool ConnectWithTicket(const TArray<uint8>& Ticket);

    UFUNCTION(BlueprintCallable, Category = "Nexus|Net")
    void Disconnect();

    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    ENexusNetState GetState() const;

    /** Who the server took us for (once connected). */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    int64 GetPlayerId() const { return PlayerId; }

    /** The realm the server runs (once connected). */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    FString GetRealm() const { return Realm; }

    /** Why the last connection ended, if it has. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    FString GetDisconnectReason() const { return DisconnectReason; }

    /**
     * Asks the server for a claim on Cell of sandbox zone Zone (its
     * persistence id, e.g. "Regolith.DigSite"). Returns the request id, or
     * 0 if not connected. The answer arrives through OnClaimAnswered and
     * GetClaimResult.
     */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Net")
    int32 RequestClaimCell(const FString& Zone, FIntVector Cell);

    /** The answer to a claim request; Outcome is Pending until it arrives. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    FNexusClaimResult GetClaimResult(int32 RequestId) const;

    /** Who holds a cell, as far as the server has told us (0: nobody we know of). */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    int64 GetKnownOwner(const FString& Zone, FIntVector Cell) const;

    /** Most moves reported to the server per second. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Net")
    float MoveRate = 30.f;

    /** The last position reported to the server (world cm), and whether there has been one. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    bool GetReportedPosition(FVector& OutPosition) const;

    /** How many times the server has corrected the local pawn since connecting. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    int32 GetCorrectionCount() const { return CorrectionCount; }

    /** The other players in range, as shown. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    TArray<ANexusRemotePlayer*> GetRemotePlayers() const;

    /** The shown actor for a player in range, or null. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    ANexusRemotePlayer* FindRemotePlayer(int64 Player) const;

    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetConnected OnConnected;

    /** The server put the local pawn back at Location after an impossible move. */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetCorrected OnCorrected;

    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetRemotePlayerChanged OnRemotePlayerAppeared;

    /** Raised just before the actor is destroyed. */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetRemotePlayerChanged OnRemotePlayerLeft;

    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetDisconnected OnDisconnected;

    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetClaimAnswered OnClaimAnswered;

    /** Somebody (perhaps this player) claimed a cell. */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetCellClaimed OnCellClaimed;

    // FTickableGameObject
    virtual void Tick(float DeltaTime) override;
    virtual TStatId GetStatId() const override;
    virtual bool IsTickable() const override { return Client != nullptr; }
    virtual bool IsTickableWhenPaused() const override { return true; }
    virtual bool IsTickableInEditor() const override { return false; }
    virtual ETickableTickType GetTickableTickType() const override { return ETickableTickType::Conditional; }

private:
    static FString CellKey(const FString& Zone, FIntVector Cell);
    void DropClient();
    /** Reports the local pawn's movement if it's due (or Force). */
    void SendMove(float DeltaTime, bool bForce);
    /** Sends the local pawn's avatar if it changed since it was last sent. */
    void SendLookIfChanged();
    /** Puts the local pawn where a correction says. */
    void ApplyCorrection(const FVector& Location);
    /** Spawns, moves and removes remote players to match the latest snapshots. */
    void SyncRemotePlayers();
    void RemoveRemotePlayers();
    APawn* LocalPawn() const;

    NexusNetClient* Client = nullptr;
    int64 PlayerId = 0;
    FString Realm;
    FString DisconnectReason;
    float SinceMove = 0.f;
    TOptional<FVector> ReportedPosition;
    int32 CorrectionCount = 0;
    /** The appearance block last sent (empty: none yet). */
    TArray<uint8> SentLook;
    TMap<int64, TWeakObjectPtr<ANexusRemotePlayer>> RemotePlayers;
    TMap<int32, FNexusClaimResult> Results;
    TMap<FString, int64> KnownOwners;
};
