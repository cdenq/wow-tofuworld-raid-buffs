/*
 * mod-tofu-raid-buffs: spell scripts for Tofu Worldview's raid-wide group heals and effects.
 *
 * The spell_dbc rows in tofu_2026_12_19_02_raid_group_effects.sql (internal repo) widen each spell's targets to the whole raid. These scripts keep the totals at the stock level: either the targets are cut to 5 (lowest health, or the ones that need the effect), or a fixed total is divided among everyone hit. Stock is a 5-player party, so 5 is the base number everywhere.
 */

#include "GameTime.h"
#include "Group.h"
#include "GridNotifiers.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "SpellScript.h"
#include <algorithm>
#include <map>
#include <mutex>
#include <vector>

namespace
{
    constexpr uint32 PARTY_SIZE = 5;
    constexpr uint32 SPELL_DK_ANTI_MAGIC_SHELL_TALENT = 51052;
    constexpr uint32 SPELL_DK_RUNE_TAP_PARTY = 59754;
    constexpr uint8 DRUMS_MAX_LEVEL = 79;

    // Keeps only the Players that are in the raid of `reference`. Pets and other units are dropped.
    void KeepRaidPlayers(std::list<WorldObject*>& targets, Unit const* reference)
    {
        targets.remove_if([reference](WorldObject* object)
        {
            Player* player = object->ToPlayer();
            return !player || !player->IsInRaidWith(reference);
        });
    }

    float HealthPct(WorldObject const* object)
    {
        Unit const* unit = object->ToUnit();
        return unit ? unit->GetHealthPct() : 100.0f;
    }

    // Keeps the `count` lowest-health objects (by health percentage).
    void KeepLowest(std::list<WorldObject*>& targets, uint32 count)
    {
        if (targets.size() <= count)
            return;

        targets.sort([](WorldObject const* a, WorldObject const* b) { return HealthPct(a) < HealthPct(b); });
        targets.resize(count);
    }
}

// Prayer of Healing, Holy Nova heal, Vampiric Embrace group heal: the heal reaches the whole raid, and above 5 targets the amount is divided so the total stays 5 targets' worth. At 5 targets or fewer every target gets the stock amount.
class spell_tofu_divide_heal : public SpellScript
{
    PrepareSpellScript(spell_tofu_divide_heal);

    // Prayer of Healing: the target's raid within the radius of the target.
    void FilterAroundTarget(std::list<WorldObject*>& targets)
    {
        Unit* reference = GetExplTargetUnit();
        if (!reference)
            reference = GetCaster();

        KeepRaidPlayers(targets, reference);
        _count = targets.size();
    }

    // Holy Nova and Vampiric Embrace: the caster's raid.
    void FilterAroundCaster(std::list<WorldObject*>& targets)
    {
        KeepRaidPlayers(targets, GetCaster());
        _count = targets.size();
    }

    void ScaleHeal(SpellEffIndex /*effIndex*/)
    {
        if (_count > PARTY_SIZE)
            SetHitHeal(int32(int64(GetHitHeal()) * PARTY_SIZE / _count));
    }

    void Register() override
    {
        // Only the hook that fits this spell's target type: the core logs an error for a hook that matches no effect.
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(m_scriptSpellId);
        if (spellInfo && spellInfo->Effects[EFFECT_0].TargetB.GetTarget() == TARGET_UNIT_DEST_AREA_ALLY)
            OnObjectAreaTargetSelect += SpellObjectAreaTargetSelectFn(spell_tofu_divide_heal::FilterAroundTarget, EFFECT_0, TARGET_UNIT_DEST_AREA_ALLY);
        else
            OnObjectAreaTargetSelect += SpellObjectAreaTargetSelectFn(spell_tofu_divide_heal::FilterAroundCaster, EFFECT_0, TARGET_UNIT_CASTER_AREA_RAID);
        OnEffectHitTarget += SpellEffectFn(spell_tofu_divide_heal::ScaleHeal, EFFECT_0, SPELL_EFFECT_HEAL);
    }

private:
    uint32 _count = 0;
};

// Tranquility ticks and the Glyph of Rune Tap heal: the 5 lowest-health players of the caster's raid. Rune Tap leaves out the death knight who cast it, as the core's spell_dk_rune_tap_party does.
class spell_tofu_lowest_five_heal : public SpellScript
{
    PrepareSpellScript(spell_tofu_lowest_five_heal);

    void FilterTargets(std::list<WorldObject*>& targets)
    {
        KeepRaidPlayers(targets, GetCaster());
        if (m_scriptSpellId == SPELL_DK_RUNE_TAP_PARTY)
            targets.remove(GetCaster());
        KeepLowest(targets, PARTY_SIZE);
    }

    void Register() override
    {
        OnObjectAreaTargetSelect += SpellObjectAreaTargetSelectFn(spell_tofu_lowest_five_heal::FilterTargets, EFFECT_0, TARGET_UNIT_DEST_AREA_ALLY);
    }
};

// Drums of War, Battle, and Restoration: no effect on units of level 80 or higher, as the core's spell_gen_filter_party_level_80 does for the party version of these spells.
class spell_tofu_drums_level_limit : public SpellScript
{
    PrepareSpellScript(spell_tofu_drums_level_limit);

    void FilterTargets(std::list<WorldObject*>& targets)
    {
        targets.remove_if([](WorldObject* object)
        {
            Unit* unit = object->ToUnit();
            return unit && unit->GetLevel() > DRUMS_MAX_LEVEL;
        });
    }

    void Register() override
    {
        OnObjectAreaTargetSelect += SpellObjectAreaTargetSelectFn(spell_tofu_drums_level_limit::FilterTargets, EFFECT_ALL, TARGET_UNIT_CASTER_AREA_RAID);
    }
};

// Cleansing Totem and Tremor Totem pulses: the totem's owner's raid, 5 units per pulse. Units that have something the pulse can remove come first, then the lowest health.
class spell_tofu_totem_pick_five : public SpellScript
{
    PrepareSpellScript(spell_tofu_totem_pick_five);

public:
    explicit spell_tofu_totem_pick_five(bool cleansing) : _cleansing(cleansing) { }

    bool NeedsPulse(WorldObject const* object) const
    {
        Unit const* unit = object->ToUnit();
        if (!unit)
            return false;

        constexpr uint64 TREMOR_MECHANICS = (UI64LIT(1) << MECHANIC_FEAR) | (UI64LIT(1) << MECHANIC_CHARM) | (UI64LIT(1) << MECHANIC_SLEEP);
        for (auto const& pair : unit->GetAppliedAuras())
        {
            AuraApplication const* aurApp = pair.second;
            if (aurApp->IsPositive())
                continue;

            SpellInfo const* spellInfo = aurApp->GetBase()->GetSpellInfo();
            if (_cleansing ? (spellInfo->Dispel == DISPEL_DISEASE || spellInfo->Dispel == DISPEL_POISON) : (spellInfo->GetAllEffectsMechanicMask() & TREMOR_MECHANICS) != 0)
                return true;
        }

        return false;
    }

    void FilterTargets(std::list<WorldObject*>& targets)
    {
        targets.remove_if([this](WorldObject* object) { return !object->ToUnit() || !object->ToUnit()->IsInRaidWith(GetCaster()); });
        if (targets.size() <= PARTY_SIZE)
            return;

        targets.sort([this](WorldObject const* a, WorldObject const* b)
        {
            bool const needA = NeedsPulse(a);
            bool const needB = NeedsPulse(b);
            if (needA != needB)
                return needA;

            return HealthPct(a) < HealthPct(b);
        });
        targets.resize(PARTY_SIZE);
    }

    void Register() override
    {
        OnObjectAreaTargetSelect += SpellObjectAreaTargetSelectFn(spell_tofu_totem_pick_five::FilterTargets, EFFECT_ALL, TARGET_UNIT_SRC_AREA_ALLY);
    }

private:
    bool _cleansing;
};

// 50461 - Anti-Magic Zone. Replaces the core script of the same job (spell_dk_anti_magic_zone): every member still has its own shield of the stock size, and all shields of one zone also draw from a shared pool of 5 shields' worth. Up to 5 members nothing changes; above 5 the zone as a whole absorbs no more than a 5-member zone would.
class spell_tofu_anti_magic_zone : public AuraScript
{
    PrepareAuraScript(spell_tofu_anti_magic_zone);

    bool Load() override
    {
        _absorbPct = GetSpellInfo()->Effects[EFFECT_0].CalcValue(GetCaster());
        return true;
    }

    bool Validate(SpellInfo const* /*spellInfo*/) override
    {
        return ValidateSpellInfo({ SPELL_DK_ANTI_MAGIC_SHELL_TALENT });
    }

    void CalculateAmount(AuraEffect const* /*aurEff*/, int32& amount, bool& /*canBeRecalculated*/)
    {
        Unit* caster = GetCaster();
        Unit* owner = caster ? caster->GetOwner() : nullptr;
        if (!owner)
            return;

        SpellInfo const* talentSpell = sSpellMgr->AssertSpellInfo(SPELL_DK_ANTI_MAGIC_SHELL_TALENT);
        amount = talentSpell->Effects[EFFECT_0].CalcValue(owner);
        if (Player* player = owner->ToPlayer())
            amount += int32(2 * player->GetTotalAttackPowerValue(BASE_ATTACK));

        RegisterPool(GetCasterGUID(), amount);
    }

    void Absorb(AuraEffect* /*aurEff*/, DamageInfo& dmgInfo, uint32& absorbAmount)
    {
        absorbAmount = CalculatePct(dmgInfo.GetDamage(), _absorbPct);

        std::lock_guard<std::mutex> lock(PoolMutex());
        auto it = Pools().find(GetCasterGUID());
        if (it != Pools().end())
            absorbAmount = std::min<uint32>(absorbAmount, uint32(std::max<int32>(it->second.remaining, 0)));
    }

    void AfterAbsorb(AuraEffect* /*aurEff*/, DamageInfo& /*dmgInfo*/, uint32& absorbAmount)
    {
        std::lock_guard<std::mutex> lock(PoolMutex());
        auto it = Pools().find(GetCasterGUID());
        if (it != Pools().end())
        {
            it->second.remaining -= int32(absorbAmount);
            it->second.lastUsed = GameTime::GetGameTime().count();
        }
    }

    void Register() override
    {
        DoEffectCalcAmount += AuraEffectCalcAmountFn(spell_tofu_anti_magic_zone::CalculateAmount, EFFECT_0, SPELL_AURA_SCHOOL_ABSORB);
        OnEffectAbsorb += AuraEffectAbsorbFn(spell_tofu_anti_magic_zone::Absorb, EFFECT_0);
        AfterEffectAbsorb += AuraEffectAbsorbFn(spell_tofu_anti_magic_zone::AfterAbsorb, EFFECT_0);
    }

private:
    struct Pool
    {
        int32 remaining = 0;
        int64 lastUsed = 0;
    };

    static std::map<ObjectGuid, Pool>& Pools()
    {
        static std::map<ObjectGuid, Pool> pools;
        return pools;
    }

    static std::mutex& PoolMutex()
    {
        static std::mutex mutex;
        return mutex;
    }

    // The first member's shield sets the pool: 5 shields. Pools nobody touched for 2 minutes (zones last 10 seconds) are dropped.
    static void RegisterPool(ObjectGuid zoneGuid, int32 memberShield)
    {
        std::lock_guard<std::mutex> lock(PoolMutex());
        int64 const now = GameTime::GetGameTime().count();
        for (auto it = Pools().begin(); it != Pools().end();)
        {
            if (now - it->second.lastUsed > 120)
                it = Pools().erase(it);
            else
                ++it;
        }

        auto found = Pools().find(zoneGuid);
        if (found == Pools().end())
            Pools()[zoneGuid] = { int32(int64(memberShield) * PARTY_SIZE), now };
    }

    uint32 _absorbPct = 0;
};

void AddSC_tofu_raid_buffs()
{
    RegisterSpellScript(spell_tofu_divide_heal);
    RegisterSpellScript(spell_tofu_lowest_five_heal);
    RegisterSpellScript(spell_tofu_drums_level_limit);
    RegisterSpellScriptWithArgs(spell_tofu_totem_pick_five, "spell_tofu_cleansing_totem_pick_five", true);
    RegisterSpellScriptWithArgs(spell_tofu_totem_pick_five, "spell_tofu_tremor_totem_pick_five", false);
    RegisterSpellScript(spell_tofu_anti_magic_zone);
}

void Addmod_tofu_raid_buffsScripts()
{
    AddSC_tofu_raid_buffs();
}
