#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "NexusGatewaySubsystem.generated.h"

class FJsonObject;

UENUM(BlueprintType)
enum class ENexusAccountState : uint8
{
    SignedOut,
    /** Waiting for the gateway to answer a sign-up or sign-in. */
    SigningIn,
    SignedIn,
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FNexusAccountChanged);

/**
 * UNexusGatewaySubsystem
 *
 * Signs the player in to the gateway (nexus_gateway, ADR-014) and gets
 * them into the realm servers with real tickets. Once signed in it follows
 * the player: whenever they are in a realm (after portal travel, say), it
 * asks the gateway for a ticket to that realm's server and connects
 * UNexusNetSubsystem with it; in a realm with no server it leaves the old
 * one and plays offline. The player id the servers see is the account's.
 *
 * Start a gateway and a server sharing a key (see nexus_gateway --help),
 * then sign in from the pause menu's Account page, from the console
 * (nexus.Gateway <url>, nexus.SignUp <name> <password>,
 * nexus.SignIn <name> <password>, nexus.SignOut), or on the command line:
 * -NexusGateway=http://127.0.0.1:8080 -NexusUser=<name> -NexusPassword=<password>
 * (development convenience: a password on a command line is visible to
 * other programs on the machine).
 *
 * The session token lives in memory only: signing in again is needed after
 * a restart. Ticks while the game is paused, so signing in from the pause
 * menu works.
 */
UCLASS()
class NEXUSCORE_API UNexusGatewaySubsystem : public UGameInstanceSubsystem, public FTickableGameObject
{
    GENERATED_BODY()

public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;

    /** The gateway's base URL, e.g. http://127.0.0.1:8080. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Gateway")
    void SetGatewayUrl(const FString& Url);

    UFUNCTION(BlueprintPure, Category = "Nexus|Gateway")
    FString GetGatewayUrl() const { return GatewayUrl; }

    /** Makes an account, then signs in to it. False if a request is already waiting. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Gateway")
    bool SignUp(const FString& Name, const FString& Password);

    /** Signs in. False if a request is already waiting. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Gateway")
    bool SignIn(const FString& Name, const FString& Password);

    /** Ends the sign-in and leaves the realm server. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Gateway")
    void SignOut();

    /** Asks for a ticket to Realm's server and connects with it. False if not signed in. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Gateway")
    bool JoinRealm(FName Realm);

    UFUNCTION(BlueprintPure, Category = "Nexus|Gateway")
    ENexusAccountState GetAccountState() const { return State; }

    /** The signed-in account's name, as it was made. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Gateway")
    FString GetAccountName() const { return AccountName; }

    /** The signed-in account's player id (0 when signed out). */
    UFUNCTION(BlueprintPure, Category = "Nexus|Gateway")
    int64 GetAccountPlayerId() const { return AccountPlayer; }

    /** What went wrong last (empty after a success), worded for players. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Gateway")
    FString GetLastError() const { return LastError; }

    /** The realm the last ticket was for (None: none yet). */
    UFUNCTION(BlueprintPure, Category = "Nexus|Gateway")
    FName GetTicketRealm() const { return TicketRealm; }

    /** True while a ticket request is waiting for the gateway. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Gateway")
    bool IsJoining() const { return PendingJoin != NAME_None; }

    /** Join whichever realm the player is in, automatically. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Gateway")
    bool bFollowRealm = true;

    /** Raised whenever the account state, the error or the joined realm changes. */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Gateway")
    FNexusAccountChanged OnAccountChanged;

    /**
     * Reads -NexusGateway=<url>, -NexusUser=<name> and -NexusPassword=<password>
     * from a command line. True if it names a gateway.
     */
    static bool ParseCommandLine(const TCHAR* CommandLine, FString& OutUrl, FString& OutName, FString& OutPassword);

    // FTickableGameObject
    virtual void Tick(float DeltaTime) override;
    virtual TStatId GetStatId() const override;
    virtual bool IsTickable() const override { return State == ENexusAccountState::SignedIn; }
    virtual bool IsTickableWhenPaused() const override { return true; }
    virtual bool IsTickableInEditor() const override { return false; }
    virtual ETickableTickType GetTickableTickType() const override { return ETickableTickType::Conditional; }

private:
    using FHandler = TFunction<void(int32 /*Status*/, const TSharedPtr<FJsonObject>& /*Body*/)>;

    /** Sends a JSON request to the gateway; Handler runs on the game thread unless signed out meanwhile. */
    void Send(const FString& Verb, const FString& Path, const TSharedPtr<FJsonObject>& Body, FHandler Handler);
    void StartSignIn(const FString& Name, const FString& Password);
    void Fail(const FString& Message);
    void Changed();
    /** The realm of the world the player is in (None: none, or not a realm). */
    FName CurrentRealm() const;
    class UNexusNetSubsystem* Net() const;

    FString GatewayUrl = TEXT("http://127.0.0.1:8080");
    ENexusAccountState State = ENexusAccountState::SignedOut;
    FString Session;
    FString AccountName;
    int64 AccountPlayer = 0;
    FString LastError;
    /** The realm being followed: the one the player was last seen in. */
    FName FollowedRealm;
    FName PendingJoin;
    FName TicketRealm;
    /** Bumped on sign-in and sign-out, so answers to older requests are ignored. */
    uint32 Generation = 0;
};
