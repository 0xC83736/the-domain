#pragma once

#include "CoreMinimal.h"
#include "HAL/PlatformProcess.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "NexusRemoteNpc.h"
#include "NexusNetSubsystem.generated.h"

struct NexusNetClient;
class ANexusRemotePlayer;
class ANexusSandboxZone;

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
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FNexusNetTerrainRefused, int32, RequestId, const FString&, Reason);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FNexusNetZoneChanged, ANexusSandboxZone*, Zone);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_FiveParams(FNexusNetNpcHit, int64, Instance, float, Damage, float, HealthLeft, bool,
                                              bKilled, FVector, Location);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FNexusNetNpcHitRefused, int64, Instance, const FString&, Reason);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FNexusNetNpcAttacked, int64, Instance, int64, TargetPlayer, float, Damage);

/** The kinds of damage the server's combat knows (nexus_combat DamageType, NEXUS_NET_DAMAGE_*). */
UENUM(BlueprintType)
enum class ENexusDamageType : uint8
{
    Slash = 0,
    Pierce = 1,
    Blunt = 2,
    Fire = 3,
    Frost = 4,
    Shock = 5,
    Arcane = 6,
    Radiation = 7,
};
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
 * While connected it records the local character's input every frame and
 * reports its movement (up to MoveRate a second) with the recent input. The
 * server replays the input through its own copy of the character mover and
 * corrects moves that end up too far from where it got; the subsystem puts
 * the pawn where the correction says (ADR-010, ADR-012).
 *
 * Sandbox zones with a PersistenceId are the server's while connected: the
 * subsystem asks for each zone's edit log, replays it onto the zone, sends
 * terrain edits to the server (RequestTerrainEdit, used by the terrain
 * tool) and applies the edits the server sends, everyone's in one order. The server only tells a player about what happens near them
 * (area of interest, ADR-009), including the other players: each one in
 * range is shown as an ANexusRemotePlayer, interpolated between snapshots,
 * wearing their own avatar. The local pawn's avatar is sent whenever it
 * changes (ADR-011). NPCs in range (ADR-031) are shown as ANexusRemoteNpc,
 * dressed from NpcLooks by their enemy id.
 *
 * Ticks while the game is paused, so the connection survives the pause menu.
 */
UCLASS(Config = Game)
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

    /**
     * DEVELOPMENT ONLY, for playing in the editor: starts the repo's
     * target/release/nexus_server.exe for RealmName (--dev, --no-save, with
     * core/nexus_server/realms/<RealmName>.worldgen.json) on Port, unless one
     * of ours already runs. It is stopped by StopLocalServer or when the game
     * ends. False if the server isn't built or won't start.
     */
    bool StartLocalServer(const FString& RealmName, int32 Port);
    void StopLocalServer();
    bool IsLocalServerRunning();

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

    /**
     * Asks the server to dig (bAdd false) or build a sphere of Radius cm at
     * WorldLocation in Zone, which must be server-owned. Returns the request
     * id, or 0 if not sent. The edit shows when the server sends it back;
     * a refusal arrives through OnTerrainEditRefused.
     */
    int32 RequestTerrainEdit(ANexusSandboxZone* Zone, FVector WorldLocation, float Radius, bool bAdd);

    /** True while a terrain edit request is waiting for the server's answer. */
    bool IsTerrainRequestPending(int32 RequestId) const { return TerrainRequests.Contains(RequestId); }

    /** How many server edits have been applied to the zone with this persistence id (-1: none synced). */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    int32 GetSyncedEditCount(const FString& ZoneId) const;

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

    /** The NPCs in range, as shown (dying ones included until they go). */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    TArray<ANexusRemoteNpc*> GetRemoteNpcs() const;

    /** The shown actor for an NPC instance in range, or null. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    ANexusRemoteNpc* FindRemoteNpc(int64 Instance) const;

    /** How each enemy id looks (ADR-032's enemy_id -> asset table). Set in DefaultGame.ini. */
    UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    TArray<FNexusNpcLook> NpcLooks;

    /** NpcLooks' entry for an enemy id, or null. */
    const FNexusNpcLook* FindNpcLook(int32 EnemyId) const;

    /**
     * Asks the server to resolve a hit on an NPC instance: Damage of Type,
     * from a weapon that reaches RangeCm (the server refuses a hit from
     * further, measured on the ground, ADR-037). The server decides the
     * damage actually dealt; the answer arrives through OnNpcHit or
     * OnNpcHitRefused, and the NPC's health through the snapshots.
     * HitLocation (world cm) is handed back with OnNpcHit, for the HUD.
     * Returns the request id, or 0 if not sent (not connected).
     */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Net")
    int32 RequestNpcHit(int64 Instance, float Damage, float RangeCm, ENexusDamageType Type, FVector HitLocation);

    /**
     * The seed the realm's generated land is built from (ADR-039), as the
     * server sent it on connecting; 0 if the realm has none or not connected.
     * ANexusCinderRealm builds its land from it, so it matches the server's.
     */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    int32 GetLayoutSeed() const { return LayoutSeed; }

    /**
     * This player was hurt by something only this client simulates (a lava
     * burn): passed to the server, which keeps the player's health (ADR-039).
     * Sent a few times a second, added up.
     */
    void ReportSelfHarm(float Amount);

    /** How many times the server has said this player's health ran out. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    int32 GetFallCount() const { return FallCount; }

    /** An NPC near this player struck someone (perhaps this player), as the server decided (ADR-039). */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetNpcAttacked OnNpcAttacked;

    /** The server dealt a hit this player asked for. */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetNpcHit OnNpcHit;

    /** The server refused a hit this player asked for (out of range, already dead, ...). */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetNpcHitRefused OnNpcHitRefused;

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

    /** The server refused a terrain edit this player asked for. */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetTerrainRefused OnTerrainEditRefused;

    /** Server edits changed a zone (raised once per tick per zone). */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Net")
    FNexusNetZoneChanged OnZoneEdited;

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
    FProcHandle LocalServer;
    static FString CellKey(const FString& Zone, FIntVector Cell);
    void DropClient();
    /** Records this frame's input of the local character. */
    void RecordInput(float DeltaTime);
    /** Hands the current world's zones to the server, if not done yet. */
    void SyncZones();
    /** Gives the zones back to their local saves. */
    void ReleaseZones();
    ANexusSandboxZone* SyncedZone(const FString& ZoneId) const;
    /** Reports the local pawn's movement if it's due (or Force). */
    void SendMove(float DeltaTime, bool bForce);
    /** Sends the local pawn's avatar if it changed since it was last sent. */
    void SendLookIfChanged();
    /** Puts the local pawn where a correction says, moving as it says. */
    void ApplyCorrection(const FVector& Location, const FVector& Velocity, bool bAirborne);
    /** Spawns, moves and removes remote players to match the latest snapshots. */
    void SyncRemotePlayers();
    void RemoveRemotePlayers();
    /** Spawns, updates and removes NPCs to match the latest snapshot. */
    void SyncRemoteNpcs();
    void RemoveRemoteNpcs();
    /** The server says an NPC died: it plays out and stops being tracked. */
    void NpcKilled(int64 Instance);
    void NpcAttacked(int64 Instance, int64 TargetPlayer, float Damage);
    /** The local pawn's health component, if any. */
    class UNexusHealthComponent* LocalHealth() const;
    void SendSelfHarm(float DeltaTime);
    APawn* LocalPawn() const;

    NexusNetClient* Client = nullptr;
    int64 PlayerId = 0;
    FString Realm;
    FString DisconnectReason;
    float SinceMove = 0.f;
    TOptional<FVector> ReportedPosition;
    int32 CorrectionCount = 0;
    int32 LayoutSeed = 0;
    int32 FallCount = 0;
    /** Self-harm not yet sent, and seconds since some was. */
    float PendingHarm = 0.f;
    float SinceHarmSent = 0.f;
    /** The appearance block last sent (empty: none yet). */
    TArray<uint8> SentLook;
    TMap<int64, TWeakObjectPtr<ANexusRemotePlayer>> RemotePlayers;
    TMap<int64, TWeakObjectPtr<ANexusRemoteNpc>> RemoteNpcs;
    struct FPendingHit
    {
        int64 Instance = 0;
        FVector Location = FVector::ZeroVector;
    };
    /** Hit requests waiting for an answer: the NPC instance each hit, and where. */
    TMap<int32, FPendingHit> HitRequests;
    /** Killed NPCs still playing their death, so a late snapshot doesn't bring them back. */
    TSet<int64> DeadNpcs;
    TMap<int32, FNexusClaimResult> Results;
    TMap<FString, int64> KnownOwners;
    /** Zones the server owns now, by persistence id. */
    TMap<FString, TWeakObjectPtr<ANexusSandboxZone>> Zones;
    /** The world those zones are in. */
    TWeakObjectPtr<UWorld> ZonesWorld;
    /** Terrain edit requests waiting for an answer. */
    TSet<int32> TerrainRequests;
    /** SyncZone requests waiting for an answer: the zone each asked for. */
    TMap<int32, FString> SyncRequests;
    /** JumpCurrentCount at the last recorded frame. */
    int32 LastJumpCount = 0;
};
