#include "NexusGatewaySubsystem.h"

#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/Base64.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NexusNetSubsystem.h"
#include "NexusRealmManifest.h"
#include "NexusZoneRegistry.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
UNexusGatewaySubsystem* GatewayFor(UWorld* World)
{
    UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
    return GI ? GI->GetSubsystem<UNexusGatewaySubsystem>() : nullptr;
}

FAutoConsoleCommandWithWorldAndArgs GatewayCommand(
    TEXT("nexus.Gateway"), TEXT("Sets the gateway to sign in to: nexus.Gateway <url>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World) {
        if (UNexusGatewaySubsystem* G = GatewayFor(World))
        {
            if (Args.Num() > 0)
            {
                G->SetGatewayUrl(Args[0]);
            }
            UE_LOG(LogNexusNet, Log, TEXT("gateway: %s"), *G->GetGatewayUrl());
        }
    }));

FAutoConsoleCommandWithWorldAndArgs SignUpCommand(
    TEXT("nexus.SignUp"), TEXT("Makes an account on the gateway and signs in: nexus.SignUp <name> <password>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World) {
        UNexusGatewaySubsystem* G = GatewayFor(World);
        if (!G || Args.Num() < 2)
        {
            UE_LOG(LogNexusNet, Warning, TEXT("usage: nexus.SignUp <name> <password>"));
            return;
        }
        G->SignUp(Args[0], Args[1]);
    }));

FAutoConsoleCommandWithWorldAndArgs SignInCommand(
    TEXT("nexus.SignIn"), TEXT("Signs in to the gateway: nexus.SignIn <name> <password>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World) {
        UNexusGatewaySubsystem* G = GatewayFor(World);
        if (!G || Args.Num() < 2)
        {
            UE_LOG(LogNexusNet, Warning, TEXT("usage: nexus.SignIn <name> <password>"));
            return;
        }
        G->SignIn(Args[0], Args[1]);
    }));

FAutoConsoleCommandWithWorldAndArgs SignOutCommand(
    TEXT("nexus.SignOut"), TEXT("Signs out of the gateway and leaves the realm server."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* World) {
        if (UNexusGatewaySubsystem* G = GatewayFor(World))
        {
            G->SignOut();
        }
    }));

FAutoConsoleCommandWithWorldAndArgs JoinCommand(
    TEXT("nexus.Join"), TEXT("Joins a realm's server through the gateway: nexus.Join [realm] (default: this realm)"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World) {
        UNexusGatewaySubsystem* G = GatewayFor(World);
        const UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(World);
        const FName Realm = Args.Num() > 0                         ? FName(*Args[0])
                            : Registry && Registry->GetRealm() ? Registry->GetRealm()->RealmId
                                                                   : NAME_None;
        if (!G || Realm.IsNone() || !G->JoinRealm(Realm))
        {
            UE_LOG(LogNexusNet, Warning, TEXT("usage: nexus.Join [realm], once signed in"));
        }
    }));

/** "Plain" http to anywhere but this machine sends passwords in the clear. */
bool IsInsecureRemote(const FString& Url)
{
    if (!Url.StartsWith(TEXT("http://"), ESearchCase::IgnoreCase))
    {
        return false;
    }
    const FString Host = Url.Mid(7);
    return !(Host.StartsWith(TEXT("127.")) || Host.StartsWith(TEXT("localhost")) || Host.StartsWith(TEXT("[::1]")));
}
} // namespace

void UNexusGatewaySubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Collection.InitializeDependency<UNexusNetSubsystem>();
    Super::Initialize(Collection);

    FString Url, Name, Password;
    if (ParseCommandLine(FCommandLine::Get(), Url, Name, Password))
    {
        SetGatewayUrl(Url);
        if (!Name.IsEmpty() && !Password.IsEmpty())
        {
            SignIn(Name, Password);
        }
    }
}

void UNexusGatewaySubsystem::Deinitialize()
{
    ++Generation; // drop any answers still on their way
    Super::Deinitialize();
}

bool UNexusGatewaySubsystem::ParseCommandLine(const TCHAR* CommandLine, FString& OutUrl, FString& OutName,
                                              FString& OutPassword)
{
    FParse::Value(CommandLine, TEXT("NexusUser="), OutName);
    FParse::Value(CommandLine, TEXT("NexusPassword="), OutPassword);
    return FParse::Value(CommandLine, TEXT("NexusGateway="), OutUrl);
}

void UNexusGatewaySubsystem::SetGatewayUrl(const FString& Url)
{
    FString Clean = Url.TrimStartAndEnd();
    while (Clean.EndsWith(TEXT("/")))
    {
        Clean.LeftChopInline(1);
    }
    if (!Clean.Contains(TEXT("://")))
    {
        Clean = TEXT("http://") + Clean;
    }
    UE_CLOG(IsInsecureRemote(Clean), LogNexusNet, Warning,
            TEXT("gateway %s is plain http on another machine: passwords would cross the network unencrypted"),
            *Clean);
    GatewayUrl = Clean;
}

UNexusNetSubsystem* UNexusGatewaySubsystem::Net() const
{
    return GetGameInstance() ? GetGameInstance()->GetSubsystem<UNexusNetSubsystem>() : nullptr;
}

FName UNexusGatewaySubsystem::CurrentRealm() const
{
    const UWorld* World = GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr;
    const UNexusZoneRegistry* Registry = World ? UNexusZoneRegistry::Get(World) : nullptr;
    const UNexusRealmManifest* Realm = Registry ? Registry->GetRealm() : nullptr;
    return Realm ? Realm->RealmId : NAME_None;
}

void UNexusGatewaySubsystem::Changed()
{
    OnAccountChanged.Broadcast();
}

void UNexusGatewaySubsystem::Fail(const FString& Message)
{
    LastError = Message;
    UE_LOG(LogNexusNet, Warning, TEXT("gateway: %s"), *Message);
    Changed();
}

namespace
{
/** The gateway's own words for a failure, or a stand-in. */
FString ErrorText(int32 Status, const TSharedPtr<FJsonObject>& Body, const FString& Url)
{
    FString Message;
    if (Body.IsValid() && Body->TryGetStringField(TEXT("message"), Message) && !Message.IsEmpty())
    {
        return Message;
    }
    return Status == 0 ? FString::Printf(TEXT("can't reach the gateway at %s"), *Url)
                       : FString::Printf(TEXT("the gateway answered %d"), Status);
}

FString ErrorCode(const TSharedPtr<FJsonObject>& Body)
{
    FString Code;
    if (Body.IsValid())
    {
        Body->TryGetStringField(TEXT("error"), Code);
    }
    return Code;
}
} // namespace

void UNexusGatewaySubsystem::Send(const FString& Verb, const FString& Path, const TSharedPtr<FJsonObject>& Body,
                                  FHandler Handler)
{
    const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
    Request->SetURL(GatewayUrl + Path);
    Request->SetVerb(Verb);
    Request->SetHeader(TEXT("Accept"), TEXT("application/json"));
    Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
    if (!Session.IsEmpty())
    {
        Request->SetHeader(TEXT("Authorization"), TEXT("Bearer ") + Session);
    }
    FString Text = TEXT("{}");
    if (Body.IsValid())
    {
        Text.Reset();
        const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
            TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text);
        FJsonSerializer::Serialize(Body.ToSharedRef(), Writer);
    }
    Request->SetContentAsString(Text);
    Request->SetTimeout(10.f);

    TWeakObjectPtr<UNexusGatewaySubsystem> Self(this);
    const uint32 Sent = Generation;
    Request->OnProcessRequestComplete().BindLambda(
        [Self, Sent, Handler = MoveTemp(Handler)](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected) {
            UNexusGatewaySubsystem* S = Self.Get();
            if (!S || S->Generation != Sent)
            {
                return; // signed in or out since: not for us any more
            }
            const int32 Status = bConnected && Response.IsValid() ? Response->GetResponseCode() : 0;
            TSharedPtr<FJsonObject> Json;
            if (Response.IsValid())
            {
                const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Response->GetContentAsString());
                FJsonSerializer::Deserialize(Reader, Json);
            }
            Handler(Status, Json);
        });
    Request->ProcessRequest();
}

bool UNexusGatewaySubsystem::SignUp(const FString& Name, const FString& Password)
{
    if (State == ENexusAccountState::SigningIn)
    {
        return false;
    }
    SignOut();
    State = ENexusAccountState::SigningIn;
    LastError.Reset();
    Changed();
    const TSharedPtr<FJsonObject> Body = MakeShared<FJsonObject>();
    Body->SetStringField(TEXT("name"), Name);
    Body->SetStringField(TEXT("password"), Password);
    Send(TEXT("POST"), TEXT("/v1/accounts"), Body, [this, Name, Password](int32 Status, const TSharedPtr<FJsonObject>& Json) {
        if (Status == 201)
        {
            UE_LOG(LogNexusNet, Log, TEXT("gateway: made account %s"), *Name);
            StartSignIn(Name, Password);
            return;
        }
        State = ENexusAccountState::SignedOut;
        Fail(ErrorText(Status, Json, GatewayUrl));
    });
    return true;
}

bool UNexusGatewaySubsystem::SignIn(const FString& Name, const FString& Password)
{
    if (State == ENexusAccountState::SigningIn)
    {
        return false;
    }
    SignOut();
    State = ENexusAccountState::SigningIn;
    LastError.Reset();
    Changed();
    StartSignIn(Name, Password);
    return true;
}

void UNexusGatewaySubsystem::StartSignIn(const FString& Name, const FString& Password)
{
    const TSharedPtr<FJsonObject> Body = MakeShared<FJsonObject>();
    Body->SetStringField(TEXT("name"), Name);
    Body->SetStringField(TEXT("password"), Password);
    Send(TEXT("POST"), TEXT("/v1/login"), Body, [this](int32 Status, const TSharedPtr<FJsonObject>& Json) {
        FString Token, Name;
        int64 Player = 0;
        if (Status == 200 && Json.IsValid() && Json->TryGetStringField(TEXT("session"), Token) &&
            Json->TryGetStringField(TEXT("name"), Name) && Json->TryGetNumberField(TEXT("player"), Player))
        {
            Session = Token;
            AccountName = Name;
            AccountPlayer = Player;
            State = ENexusAccountState::SignedIn;
            FollowedRealm = NAME_None; // so Tick joins the realm we're in
            UE_LOG(LogNexusNet, Log, TEXT("gateway: signed in as %s (player %lld)"), *AccountName, AccountPlayer);
            Changed();
            return;
        }
        State = ENexusAccountState::SignedOut;
        Fail(ErrorText(Status, Json, GatewayUrl));
    });
}

void UNexusGatewaySubsystem::SignOut()
{
    ++Generation;
    const bool bWasSignedIn = State != ENexusAccountState::SignedOut;
    if (!Session.IsEmpty())
    {
        Send(TEXT("POST"), TEXT("/v1/logout"), nullptr, [](int32, const TSharedPtr<FJsonObject>&) {});
        ++Generation; // the answer doesn't matter
    }
    if (UNexusNetSubsystem* N = Net(); N && !TicketRealm.IsNone())
    {
        N->Disconnect();
    }
    Session.Reset();
    AccountName.Reset();
    AccountPlayer = 0;
    FollowedRealm = NAME_None;
    PendingJoin = NAME_None;
    TicketRealm = NAME_None;
    State = ENexusAccountState::SignedOut;
    if (bWasSignedIn)
    {
        UE_LOG(LogNexusNet, Log, TEXT("gateway: signed out"));
        Changed();
    }
}

bool UNexusGatewaySubsystem::JoinRealm(FName Realm)
{
    if (State != ENexusAccountState::SignedIn || Realm.IsNone())
    {
        return false;
    }
    PendingJoin = Realm;
    const TSharedPtr<FJsonObject> Body = MakeShared<FJsonObject>();
    Body->SetStringField(TEXT("realm"), Realm.ToString());
    Send(TEXT("POST"), TEXT("/v1/tickets"), Body, [this, Realm](int32 Status, const TSharedPtr<FJsonObject>& Json) {
        if (PendingJoin != Realm)
        {
            return; // a later join replaced this one
        }
        PendingJoin = NAME_None;
        UNexusNetSubsystem* N = Net();
        FString Encoded;
        TArray<uint8> Ticket;
        if (Status == 200 && Json.IsValid() && Json->TryGetStringField(TEXT("ticket"), Encoded) &&
            FBase64::Decode(Encoded, Ticket) && N)
        {
            TicketRealm = Realm;
            LastError.Reset();
            UE_LOG(LogNexusNet, Log, TEXT("gateway: joining %s's server"), *Realm.ToString());
            N->ConnectWithTicket(Ticket);
            Changed();
            return;
        }
        const FString Code = ErrorCode(Json);
        if (Code == TEXT("not_signed_in"))
        {
            SignOut();
            Fail(TEXT("your sign-in expired: sign in again"));
            return;
        }
        // Not in that realm's server: don't stay in another realm's.
        if (N && !TicketRealm.IsNone() && TicketRealm != Realm)
        {
            N->Disconnect();
            TicketRealm = NAME_None;
        }
        Fail(Code == TEXT("unknown_realm")
                 ? FString::Printf(TEXT("no server runs %s right now: playing offline"), *Realm.ToString())
                 : ErrorText(Status, Json, GatewayUrl));
    });
    return true;
}

TStatId UNexusGatewaySubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UNexusGatewaySubsystem, STATGROUP_Tickables);
}

void UNexusGatewaySubsystem::Tick(float DeltaTime)
{
    if (!bFollowRealm || State != ENexusAccountState::SignedIn)
    {
        return;
    }
    const FName Here = CurrentRealm();
    if (Here.IsNone() || Here == FollowedRealm)
    {
        return;
    }
    FollowedRealm = Here;
    JoinRealm(Here);
}
