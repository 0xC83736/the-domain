#include "NexusCollisionExport.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "NexusSandboxZone.h"
#include "PhysicsEngine/BodySetup.h"

namespace NexusCollisionExportDetail
{
    double Round(double V)
    {
        const double R = FMath::RoundToDouble(V * 100.0) / 100.0;
        return R == 0.0 ? 0.0 : R; // no "-0"
    }

    FString Num(double V)
    {
        return FString::SanitizeFloat(Round(V), 0);
    }

    FString Vec(const FVector& V)
    {
        return FString::Printf(TEXT("[%s, %s, %s]"), *Num(V.X), *Num(V.Y), *Num(V.Z));
    }

    FString Quat(const FQuat& Q)
    {
        // Rotations to 1e-6: they multiply distances.
        auto Q6 = [](double V) {
            const double R = FMath::RoundToDouble(V * 1e6) / 1e6;
            return FString::SanitizeFloat(R == 0.0 ? 0.0 : R, 0);
        };
        FQuat N = Q.GetNormalized();
        if (N.W < 0.0)
        {
            N = -N; // one of the two equal quaternions, always the same one
        }
        return FString::Printf(TEXT("[%s, %s, %s, %s]"), *Q6(N.X), *Q6(N.Y), *Q6(N.Z), *Q6(N.W));
    }

    bool IsUniform(const FVector& S)
    {
        return FMath::IsNearlyEqual(S.X, S.Y, 1e-4) && FMath::IsNearlyEqual(S.Y, S.Z, 1e-4);
    }

    FString Convex(const TArray<FVector>& Points)
    {
        TArray<FString> Parts;
        for (const FVector& P : Points)
        {
            Parts.Add(Vec(P));
        }
        return FString::Printf(TEXT("\"convex\": {\"points\": [%s]}"), *FString::Join(Parts, TEXT(", ")));
    }

    /**
     * Points on a sphere, or a capsule along Z (HalfLength between the
     * hemispheres' centres), for shapes that non-uniform scale distorts.
     */
    TArray<FVector> SpherePoints(const FVector& Centre, double Radius, double HalfLength)
    {
        TArray<FVector> Points;
        constexpr int32 Rings = 6, Segments = 12;
        for (int32 R = 0; R <= Rings; ++R)
        {
            const double Phi = PI * R / Rings;
            const double Z = FMath::Cos(Phi) * Radius;
            const double Ring = FMath::Sin(Phi) * Radius;
            const int32 Count = (R == 0 || R == Rings) ? 1 : Segments;
            for (const bool bUpper : {true, false})
            {
                const double Offset = bUpper ? HalfLength : -HalfLength;
                const bool bSphere = HalfLength == 0.0;
                if (bSphere ? !bUpper : ((bUpper && R > Rings / 2) || (!bUpper && R < Rings / 2)))
                {
                    continue; // upper rings on the upper centre, lower on the lower; a sphere once
                }
                for (int32 S = 0; S < Count; ++S)
                {
                    const double Theta = 2.0 * PI * S / Segments;
                    Points.Add(Centre + FVector(FMath::Cos(Theta) * Ring, FMath::Sin(Theta) * Ring, Z + Offset));
                }
            }
        }
        return Points;
    }

    TArray<FVector> Transformed(const TArray<FVector>& Local, const FTransform& T)
    {
        TArray<FVector> Out;
        for (const FVector& P : Local)
        {
            Out.Add(T.TransformPosition(P));
        }
        return Out;
    }

    /** The JSON shapes of one component's simple collision. */
    void Shapes(const UStaticMeshComponent* C, TArray<FString>& Out, TArray<FString>* Skipped)
    {
        const UBodySetup* Body = C->GetStaticMesh() ? C->GetStaticMesh()->GetBodySetup() : nullptr;
        const FTransform T = C->GetComponentTransform();
        const FVector S = T.GetScale3D();
        const FString Name = C->GetOwner()->GetActorNameOrLabel();
        const int32 Before = Out.Num();
        auto Add = [&](const FString& Shape) {
            Out.Add(FString::Printf(TEXT("    {\"actor\": \"%s\", %s}"), *Name.ReplaceCharWithEscapedChar(), *Shape));
        };
        if (Body)
        {
            for (const FKBoxElem& B : Body->AggGeom.BoxElems)
            {
                const FTransform Elem(B.Rotation, B.Center);
                const FVector Half(B.X / 2.0, B.Y / 2.0, B.Z / 2.0);
                if (B.Rotation.IsNearlyZero() || IsUniform(S))
                {
                    const FTransform World = Elem * T;
                    Add(FString::Printf(TEXT("\"box\": {\"centre\": %s, \"half\": %s, \"rot\": %s}"),
                                        *Vec(World.GetLocation()), *Vec(Half * S.GetAbs()), *Quat(World.GetRotation())));
                }
                else
                {
                    TArray<FVector> Corners;
                    for (int32 I = 0; I < 8; ++I)
                    {
                        Corners.Add(Elem.TransformPosition(
                            FVector(I & 1 ? Half.X : -Half.X, I & 2 ? Half.Y : -Half.Y, I & 4 ? Half.Z : -Half.Z)));
                    }
                    Add(Convex(Transformed(Corners, T)));
                }
            }
            for (const FKSphereElem& E : Body->AggGeom.SphereElems)
            {
                if (IsUniform(S))
                {
                    Add(FString::Printf(TEXT("\"sphere\": {\"centre\": %s, \"radius\": %s}"),
                                        *Vec(T.TransformPosition(E.Center)), *Num(E.Radius * FMath::Abs(S.X))));
                }
                else
                {
                    Add(Convex(Transformed(SpherePoints(E.Center, E.Radius, 0.0), T)));
                }
            }
            for (const FKSphylElem& E : Body->AggGeom.SphylElems)
            {
                const FTransform Elem(E.Rotation, E.Center);
                if (IsUniform(S))
                {
                    const FTransform World = Elem * T;
                    const FVector Axis = World.GetRotation().GetUpVector() * (E.Length / 2.0 * FMath::Abs(S.X));
                    Add(FString::Printf(TEXT("\"capsule\": {\"a\": %s, \"b\": %s, \"radius\": %s}"),
                                        *Vec(World.GetLocation() - Axis), *Vec(World.GetLocation() + Axis),
                                        *Num(E.Radius * FMath::Abs(S.X))));
                }
                else
                {
                    Add(Convex(Transformed(Transformed(SpherePoints(FVector::ZeroVector, E.Radius, E.Length / 2.0), Elem), T)));
                }
            }
            for (const FKConvexElem& E : Body->AggGeom.ConvexElems)
            {
                if (E.VertexData.Num() >= 4)
                {
                    Add(Convex(Transformed(Transformed(E.VertexData, E.GetTransform()), T)));
                }
            }
        }
        if (Out.Num() == Before && Skipped)
        {
            Skipped->Add(FString::Printf(TEXT("%s.%s (no simple collision)"), *Name, *C->GetName()));
        }
    }
}

FString UNexusCollisionExport::ExportWorld(UWorld* World, const FString& Realm, TArray<FString>* Skipped)
{
    using namespace NexusCollisionExportDetail;
    TArray<const UStaticMeshComponent*> Components;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        const AActor* Actor = *It;
        if (Actor->IsA<APawn>() || Actor->IsA<ANexusSandboxZone>())
        {
            continue;
        }
        TArray<UStaticMeshComponent*> Meshes;
        Actor->GetComponents(Meshes);
        for (const UStaticMeshComponent* C : Meshes)
        {
            if (C->GetStaticMesh() && C->IsCollisionEnabled() && C->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block)
            {
                Components.Add(C);
            }
        }
    }
    Components.Sort([](const UStaticMeshComponent& A, const UStaticMeshComponent& B) {
        const FString NA = A.GetOwner()->GetActorNameOrLabel(), NB = B.GetOwner()->GetActorNameOrLabel();
        return NA != NB ? NA < NB : A.GetName() < B.GetName();
    });

    TArray<FString> Shapes;
    for (const UStaticMeshComponent* C : Components)
    {
        NexusCollisionExportDetail::Shapes(C, Shapes, Skipped);
    }
    return FString::Printf(TEXT("{\n  \"realm\": \"%s\",\n  \"shapes\": [\n%s\n  ]\n}\n"), *Realm,
                           *FString::Join(Shapes, TEXT(",\n")));
}

bool UNexusCollisionExport::WriteWorldCollision(UObject* WorldContext, const FString& Realm, const FString& Path)
{
    UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
    if (!World)
    {
        return false;
    }
    TArray<FString> Skipped;
    const FString Text = ExportWorld(World, Realm, &Skipped);
    for (const FString& S : Skipped)
    {
        UE_LOG(LogTemp, Warning, TEXT("collision export: skipped %s"), *S);
    }
    return FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

FString UNexusCollisionExport::CollisionFilePath(const FString& Realm)
{
    return FPaths::ConvertRelativePathToFull(
        FPaths::Combine(FPaths::ProjectDir(), TEXT("../core/nexus_server/realms"), Realm + TEXT(".collision.json")));
}
