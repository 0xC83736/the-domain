#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "NexusCinderLayout.h"
#include "NexusCinderRealm.generated.h"

class UBoxComponent;
class UMaterialInterface;
class UNexusItemDefinition;
class UPointLightComponent;
class UProceduralMeshComponent;
class UStaticMesh;
class UStaticMeshComponent;

/** When Cinderreach takes a new shape. */
UENUM(BlueprintType)
enum class ENexusCinderSeed : uint8
{
    /** A new one every time the level is entered. Online it follows the clock (below), so that players see the same realm. */
    EveryVisit,
    /** A new one every ReshapeHours, the same for everybody. */
    Clock,
    /** Always Seed. */
    Fixed,
};

/** Something that can lie at a loot spot. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusCinderLoot
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loot")
    TSoftObjectPtr<UNexusItemDefinition> Item;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loot", meta = (ClampMin = "1"))
    int32 MinCount = 1;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loot", meta = (ClampMin = "1"))
    int32 MaxCount = 1;

    /** How often it is picked, against the others. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loot", meta = (ClampMin = "0.0"))
    float Weight = 1.f;
};

/**
 * ANexusCinderRealm
 *
 * Cinderreach's land, made when the level opens from a seed
 * (FNexusCinderLayout): terrain with mountains, caverns and ravines, lava,
 * basalt, boulders and loot, and a volcano that erupts now and then. A
 * player who steps in the lava catches fire (UNexusHealthComponent). Everything placed in the level stays
 * where it is (the gate and arrival cache stand on ground that is always
 * flat) except the actors tagged CampTag, which move together to the
 * seed's camp site.
 *
 * nexus.CinderSeed <n> in the console, before entering, picks the seed
 * (0: as set here). The seed in use is written to the log. Online, the
 * realm server's seed wins (UNexusNetSubsystem::GetLayoutSeed, ADR-039): the
 * server builds the same land to walk its enemies over, and when its seed
 * arrives after the land was built, the land is built again from it.
 */
UCLASS(ClassGroup = (Nexus), meta = (DisplayName = "Nexus Cinder Realm"))
class NEXUSCORE_API ANexusCinderRealm : public AActor
{
    GENERATED_BODY()

public:
    ANexusCinderRealm();

    /** Actors with this tag are the camp. */
    static const FName CampTag;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder")
    ENexusCinderSeed SeedMode = ENexusCinderSeed::EveryVisit;

    /** The seed when SeedMode is Fixed, and the one shown in the editor. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder", meta = (ClampMin = "1"))
    int32 Seed = 7;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder", meta = (ClampMin = "1"))
    int32 ReshapeHours = 1;

    /** Where the CampTag actors were placed: the middle of their floor. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder")
    FVector CampPlacedAt = FVector::ZeroVector;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder|Look")
    TObjectPtr<UMaterialInterface> GroundMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder|Look")
    TObjectPtr<UMaterialInterface> LavaMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder|Look")
    TObjectPtr<UMaterialInterface> BasaltMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder|Look")
    TObjectPtr<UMaterialInterface> ObsidianMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder|Look")
    TObjectPtr<UMaterialInterface> FlameMaterial;

    /** How long a player goes on burning after stepping out of the lava, and the health lost a second. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder|Lava", meta = (ClampMin = "0"))
    float BurnSeconds = 4.f;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder|Lava", meta = (ClampMin = "0"))
    float BurnDamagePerSecond = 4.f;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder|Loot")
    TArray<FNexusCinderLoot> LootTable;

    /**
     * Playing in the editor with no server: start a local Cinderreach server
     * and join it, so the wretches are there (ADR-040). Not in automation
     * tests (they start their own), nor with -NexusServer= on the command line.
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder|Server")
    bool bLocalServerInEditor = true;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder|Server")
    int32 LocalServerPort = 5700;

    /** Seconds between eruptions: a random time in this range. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cinder|Eruptions")
    FVector2D EruptEvery = FVector2D(35.0, 80.0);

    /** Throws lava out of the volcano. For show: it hurts nobody. */
    UFUNCTION(BlueprintCallable, Category = "Cinder")
    void Erupt();

    /** Lava bombs in the air or cooling on the ground. */
    UFUNCTION(BlueprintPure, Category = "Cinder")
    int32 GetBombCount() const { return Bombs.Num(); }

    /** The seed of the land there is now. */
    UFUNCTION(BlueprintPure, Category = "Cinder")
    int32 GetBuiltSeed() const { return Layout.Seed; }

    /** Where a seed puts the camp, for level scripts. */
    UFUNCTION(BlueprintPure, Category = "Cinder")
    static FVector CampSiteFor(int32 InSeed);

    const FNexusCinderLayout& GetLayout() const { return Layout; }

    virtual void OnConstruction(const FTransform& Transform) override;
    virtual void Tick(float DeltaTime) override;

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    /** Whether this realm started the local server, and when it next tries to join it. */
    bool bOwnsLocalServer = false;
    float JoinLocalAt = 0.f;
    int32 JoinTries = 0;
    int64 LocalPlayerId = 0;
    void JoinLocalServer();

    struct FBomb
    {
        TWeakObjectPtr<UStaticMeshComponent> Mesh;
        FVector Velocity = FVector::ZeroVector;
        FVector Land = FVector::ZeroVector;
        float Scale = 1.f;
        /** Counts down in the air, then on below zero while it cools. */
        float Left = 0.f;
    };

    int32 ChooseSeed() const;
    void Build(int32 InSeed);
    void BuildGround();
    /** The rock over caverns, and bridges. */
    void BuildRoofs();
    void BuildLava();
    void BuildRocks();
    void BuildLights();
    void BuildEdge();
    /** Sets players standing in lava alight. */
    void BurnPlayers() const;
    void MoveCamp();
    void PlaceLoot();
    /** Builds the land again from another seed: camp, loot and all (the server's seed arrived). */
    void Reshape(int32 InSeed);
    /** The realm server's seed, 0 if offline or it has none. */
    int32 ServerSeed() const;
    void SetMood();
    /** Raises pickups left on an earlier visit that the new ground has covered. */
    void UnburyPickups();
    UProceduralMeshComponent* AddMesh(UMaterialInterface* Material, bool bCollision);
    UPointLightComponent* AddLight(const FVector& At, float Candelas, float Radius);
    template <typename T> T* AddPart();

    FNexusCinderLayout Layout;
    /** Where the camp is now (MoveCamp moves it from here). */
    TOptional<FTransform> CampNow;

    /** Everything Build made. */
    UPROPERTY(Transient)
    TArray<TObjectPtr<UActorComponent>> Parts;

    UPROPERTY(Transient)
    TArray<TObjectPtr<UPointLightComponent>> LavaLights;

    UPROPERTY(Transient)
    TObjectPtr<UPointLightComponent> CraterLight;

    UPROPERTY(Transient)
    TObjectPtr<UStaticMesh> BombMesh;

    TArray<FBomb> Bombs;
    FTimerHandle EruptTimer;
    /** Counts down while an eruption lights the crater. */
    float Flare = 0.f;
};
