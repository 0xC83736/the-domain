#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusHealthComponent.generated.h"

class UMaterialInterface;
class UPointLightComponent;
class UStaticMesh;
class UStaticMeshComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FNexusFellSignature);

/**
 * UNexusHealthComponent
 *
 * The player's health. It falls with any damage dealt to the pawn through
 * the engine (AActor::TakeDamage) and with burning, comes back slowly after
 * a while without either, and is what the HUD's health bar shows. At zero
 * the player wakes where they entered the level, with full health.
 *
 * Ignite sets the pawn alight: it goes on burning, and losing health, for a
 * few seconds after whatever lit it. Lighting it again starts the time over
 * rather than adding up.
 *
 * Offline, this client keeps it. Online, the realm server does (ADR-039):
 * once its first count arrives (ApplyServerHealth) this shows the server's
 * numbers, sends what only this client knows hurt it (a lava burn: Harm) to
 * the server instead of counting it, doesn't heal by itself, and falls only
 * when the server says so (ServerFell). It goes back to keeping its own when
 * the connection ends.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusHealthComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusHealthComponent();

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Health", meta = (ClampMin = "1"))
    float MaxHealth = 100.f;

    /** Seconds without harm before health starts to come back, and how much a second. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Health", meta = (ClampMin = "0"))
    float RecoverAfter = 8.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Health", meta = (ClampMin = "0"))
    float RecoverPerSecond = 4.f;

    /** Health reached zero; the player is about to be put back at the entrance. */
    UPROPERTY(BlueprintAssignable, Category = "Health")
    FNexusFellSignature OnFell;

    UFUNCTION(BlueprintPure, Category = "Health")
    float GetHealth() const { return Health; }

    UFUNCTION(BlueprintPure, Category = "Health")
    bool IsBurning() const { return BurnLeft > 0.f; }

    UFUNCTION(BlueprintCallable, Category = "Health")
    void Harm(float Amount);

    /** Burns for Seconds from now, losing DamagePerSecond. Flames are drawn with FlameMaterial; none without it. */
    UFUNCTION(BlueprintCallable, Category = "Health")
    void Ignite(float Seconds, float DamagePerSecond, UMaterialInterface* FlameMaterial = nullptr);

    UFUNCTION(BlueprintCallable, Category = "Health")
    void Extinguish();

    /** The server's count (ADR-039): from now on the server keeps this player's health. */
    void ApplyServerHealth(float InHealth, float InMaxHealth);

    /** The server says health ran out: back to the entrance, full again. */
    void ServerFell();

    /** The connection ended: this client keeps the health again, as it is now. */
    void EndServerHealth();

    /** Whether the server keeps this player's health. */
    UFUNCTION(BlueprintPure, Category = "Health")
    bool IsServerHealth() const { return bServerHealth; }

    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void BeginPlay() override;

private:
    UFUNCTION()
    void HandleDamage(AActor* Damaged, float Damage, const UDamageType* Type, AController* By, AActor* Causer);
    void Fall();
    void MakeFlames(UMaterialInterface* Material);
    void UpdateFlames(float DeltaTime);

    float Health = 100.f;
    float SinceHarm = 0.f;
    float BurnLeft = 0.f;
    float BurnPerSecond = 0.f;
    /** 0..1: the flames grow and die down rather than popping. */
    float Blaze = 0.f;
    /** Where the pawn came into the level. */
    FTransform Entrance;
    bool bServerHealth = false;

    UPROPERTY(Transient)
    TArray<TObjectPtr<UStaticMeshComponent>> Flames;

    UPROPERTY(Transient)
    TObjectPtr<UPointLightComponent> Glow;

    UPROPERTY(Transient)
    TObjectPtr<UStaticMesh> FlameMesh;
};
