// What the journal, skill tree and level readout say about the player, in PIE
// on /Game/Maps/L_Regolith.
//
// TheDomain.Player.Panels: a level-up grants a Skill Point; a skill node
// unlocks only with the real level, points and Shards, takes its price, and
// gives points back on respec, but not while another unlocked node needs it;
// the journal starts empty, sorts quests into its tabs, and the HUD tracks the
// selected active one.

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "NexusHUDComponent.h"
#include "NexusLevelXPComponent.h"
#include "NexusQuestLogComponent.h"
#include "NexusSkillTreeComponent.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace PlayerPanelsTest
{
using namespace RealmTravelTest;

template <typename T>
T* Comp()
{
    ACharacter* Char = Character();
    return Char ? Char->FindComponentByClass<T>() : nullptr;
}

FNexusQuestEntry Quest(const TCHAR* Title, bool bAccepted)
{
    FNexusQuestEntry Q;
    Q.Title = FText::FromString(Title);
    Q.bAvailable = true;
    Q.bAccepted = bAccepted;
    FNexusQuestObjective Objective;
    Objective.Description = INVTEXT("Relay cores");
    Objective.Progress = 1;
    Objective.Target = 2;
    Q.Objectives.Add(Objective);
    return Q;
}

const FNexusSkillNode* Node(const UNexusSkillTreeComponent* Skills, FName Id)
{
    return Skills->CombatNodes.FindByPredicate([Id](const FNexusSkillNode& N) { return N.NodeId == Id; });
}
} // namespace PlayerPanelsTest

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPlayerPanelsTest, "TheDomain.Player.Panels",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FPlayerPanelsTest::RunTest(const FString& Parameters)
{
    using namespace PlayerPanelsTest;

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;
    Steps.Add([T](int32 Frame) { return ArrivedIn(T, TEXT("L_Regolith"), Frame) && Frame >= 10; });

    // 1. Levels and skills.
    Steps.Add([T](int32)
    {
        UNexusSkillTreeComponent* Skills = Comp<UNexusSkillTreeComponent>();
        UNexusLevelXPComponent* Level = Comp<UNexusLevelXPComponent>();
        UNexusHUDComponent* HUD = Comp<UNexusHUDComponent>();
        if (!T->TestNotNull(TEXT("skill tree"), Skills) || !T->TestNotNull(TEXT("level"), Level) || !T->TestNotNull(TEXT("HUD"), HUD))
        {
            return true;
        }
        const FName Blade(TEXT("BladeMastery")), Quickdraw(TEXT("Quickdraw")), Riposte(TEXT("Riposte"));
        T->TestEqual(TEXT("a new player has no Skill Points"), Skills->GetSkillPointsAvailable(), 0);
        Skills->RequestUnlockNode(Blade, Skills->GetPlayerLevel());
        T->TestFalse(TEXT("nothing unlocks without level and points"), Node(Skills, Blade)->bUnlocked);
        T->TestFalse(TEXT("and it says why"), Skills->GetLockReason(Blade, Skills->GetPlayerLevel()).IsEmpty());

        while (Level->Level < 10)
        {
            Level->GrantXP(Level->XPForNextLevel, INVTEXT("Test"));
        }
        T->TestEqual(TEXT("the skill tree sees the real level"), Skills->GetPlayerLevel(), Level->Level);
        const int32 Points = Skills->GetSkillPointsAvailable();
        T->TestEqual(TEXT("one Skill Point per level"), Points, Level->Level - 1);

        Skills->RequestUnlockNode(Riposte, Skills->GetPlayerLevel());
        T->TestFalse(TEXT("Riposte needs Blade Mastery first"), Node(Skills, Riposte)->bUnlocked);
        Skills->RequestUnlockNode(Blade, Skills->GetPlayerLevel());
        T->TestTrue(TEXT("Blade Mastery unlocks"), Node(Skills, Blade)->bUnlocked);
        T->TestEqual(TEXT("for one point"), Skills->GetSkillPointsAvailable(), Points - 1);

        HUD->ShardsBalance = 100;
        Skills->RequestUnlockNode(Quickdraw, Skills->GetPlayerLevel());
        T->TestFalse(TEXT("Quickdraw needs more Shards"), Node(Skills, Quickdraw)->bUnlocked);
        HUD->ShardsBalance = 200;
        Skills->RequestUnlockNode(Quickdraw, Skills->GetPlayerLevel());
        T->TestTrue(TEXT("Quickdraw unlocks with enough"), Node(Skills, Quickdraw)->bUnlocked);
        T->TestEqual(TEXT("and takes its price from the wallet"), int32(HUD->ShardsBalance), 50);

        Skills->RequestUnlockNode(Riposte, Skills->GetPlayerLevel());
        T->TestTrue(TEXT("Riposte unlocks after Blade Mastery"), Node(Skills, Riposte)->bUnlocked);
        T->TestFalse(TEXT("Blade Mastery can't be taken back while Riposte needs it"), Skills->CanRespecNode(Blade));
        Skills->RequestRespecNode(Riposte);
        T->TestFalse(TEXT("Riposte respecs"), Node(Skills, Riposte)->bUnlocked);
        T->TestEqual(TEXT("and gives its point back"), Skills->GetSkillPointsAvailable(), Points - 1);
        return true;
    });

    // 2. The journal and its tracker.
    Steps.Add([T](int32)
    {
        UNexusQuestLogComponent* Journal = Comp<UNexusQuestLogComponent>();
        if (!T->TestNotNull(TEXT("journal"), Journal))
        {
            return true;
        }
        T->TestEqual(TEXT("the journal starts empty"), Journal->Quests.Num(), 0);
        T->TestTrue(TEXT("nothing tracked"), Comp<UNexusHUDComponent>()->ObjectiveText.IsEmpty());
        Journal->Quests = {Quest(TEXT("First"), true), Quest(TEXT("Second"), true), Quest(TEXT("Offered"), false)};
        T->TestEqual(TEXT("two active"), Journal->CountInTab(ENexusQuestLogTab::Active), 2);
        T->TestEqual(TEXT("one on offer"), Journal->CountInTab(ENexusQuestLogTab::Available), 1);
        Journal->SetTab(ENexusQuestLogTab::Active);
        Journal->SelectQuest(1);
        T->TestEqual(TEXT("the picked quest is shown"), Journal->GetSelectedQuest(), 1);
        return true;
    });
    Steps.Add([T](int32 Frame)
    {
        if (Frame < 3)
        {
            return false;
        }
        const FString Tracked = Comp<UNexusHUDComponent>()->ObjectiveText.ToString();
        T->TestTrue(TEXT("the HUD tracks the picked quest: ") + Tracked, Tracked.Contains(TEXT("Second")) && Tracked.Contains(TEXT("1 / 2")));
        Comp<UNexusQuestLogComponent>()->Quests.Empty();
        return true;
    });
    Steps.Add([T](int32 Frame)
    {
        if (Frame < 3)
        {
            return false;
        }
        T->TestTrue(TEXT("the tracker clears with the journal"), Comp<UNexusHUDComponent>()->ObjectiveText.IsEmpty());
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Regolith")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
