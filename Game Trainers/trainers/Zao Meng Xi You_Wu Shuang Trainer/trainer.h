// trainer.h
// Zao Meng Xi You: Wu Shuang Trainer — Game-specific cheat functions.
// Uses CDPBase for CDP communication with the Electron/Cocos Creator game.
#pragma once

#include "CDPBase.h"

class Trainer : public CDPBase
{
public:
    // SteamLaunchUrl: fires steam://run/3867950//--remote-debugging-port=9222/ so Steam
    // passes the flag to the inner Electron process, bypassing the launcher wrapper exe
    // that rejects --remote-debugging-port as an unknown argument.
    Trainer() : CDPBase("zmws_trainer", CDPLaunchMethod::SteamLaunchUrl, "3867950") {}
    ~Trainer() override = default;

    // Navigate to the fightScene's gameLogic and collect all party heroes.
    // Returns early when not in a battle - including between scenes, when there is no scene at all.
    static constexpr const char *kGetHeroes =
        "  const cls = (n) => cc.js.getClassByName(n);"
        "  const sc = cc.director.getScene();"
        "  const fs = sc && sc.getComponentInChildren(cls('fightScene'));"
        "  if (!fs) return 'fail: Please use this in battle.';"
        "  const gl = fs.mGameLogic;"
        "  if (!gl) return 'fail: Game logic not found.';"
        "  const heroes = [];"
        "  for (let i = 0; i < 8; i++) {"
        "    const h = gl.getMainPlayer(i);"
        "    if (!h || !h.mProp) break;"
        "    heroes.push(h);"
        "  }";

    // ============================================================
    // Cheat Functions
    // ============================================================

    // The held cheats below apply once in the click - an error there refuses it - and then re-apply
    // on an interval while they are on. An error in a later tick is reported through reportFailure()
    // - the trainer shows "A cheat stopped working." - while being out of battle is not an error:
    // kGetHeroes just returns early. Turning one off runs its restore once, and a restore that throws
    // refuses the click.

    // Toggles "always full" HP for all party heroes.
    // Uses mLockHp — the game's own flag that blocks setHp — to prevent the damage
    // system from reducing HP between interval ticks. The interval re-locks on every
    // tick in case the game resets the flag (e.g. on entering a new battle state).
    // kGetHeroes early-returns are scoped inside the inner `fill` arrow function so
    // they don't abort the outer IIFE when not in battle.
    bool toggleInfiniteHp(bool enable, std::string &message)
    {
        if (enable)
            return executeCheat(
                "(() => {"
                "  if (window.__zmws_hpTimer) clearInterval(window.__zmws_hpTimer);"
                "  const fill = () => {"
                + std::string(kGetHeroes) +
                "    heroes.forEach(h => {"
                "      h.mProp.mLockHp = false;"
                "      h.mProp.setHp(h.mProp.getMaxHp());"
                "      h.mProp.mLockHp = true;"
                "    });"
                "  };"
                "  fill();"
                "  window.__zmws_hpTimer = setInterval(() => { try { fill(); }"
                "    catch(e) { " + reportFailure("e") + " } }, 200);"
                "  return 'ok';"
                "})()", message);
        else
            return executeCheat(
                "(() => {"
                "  if (window.__zmws_hpTimer) { clearInterval(window.__zmws_hpTimer); window.__zmws_hpTimer = null; }"
                "  (function() {"
                + std::string(kGetHeroes) +
                "    heroes.forEach(h => { h.mProp.mLockHp = false; });"
                "  })();"
                "  return 'ok';"
                "})()", message);
    }

    bool toggleInfiniteMp(bool enable, std::string &message)
    {
        if (enable)
            return executeCheat(
                "(() => {"
                "  if (window.__zmws_mpTimer) clearInterval(window.__zmws_mpTimer);"
                "  const fill = () => {"
                + std::string(kGetHeroes) +
                "    heroes.forEach(h => {"
                "      h.mProp.mLockMp = false;"
                "      h.mProp.setMp(h.mProp.getMaxMp());"
                "      h.mProp.mLockMp = true;"
                "    });"
                "  };"
                "  fill();"
                "  window.__zmws_mpTimer = setInterval(() => { try { fill(); }"
                "    catch(e) { " + reportFailure("e") + " } }, 200);"
                "  return 'ok';"
                "})()", message);
        else
            return executeCheat(
                "(() => {"
                "  if (window.__zmws_mpTimer) { clearInterval(window.__zmws_mpTimer); window.__zmws_mpTimer = null; }"
                "  (function() {"
                + std::string(kGetHeroes) +
                "    heroes.forEach(h => { h.mProp.mLockMp = false; });"
                "  })();"
                "  return 'ok';"
                "})()", message);
    }

    // Uses both mSkillFather (game-level invincibility flag) and mLockHp (blocks
    // setHp calls) for double protection. mSkillFather alone can be transiently
    // reset by attack animations, leaving a brief damage window; mLockHp closes
    // that window by preventing HP from changing at all.
    bool toggleInvincibilityMode(bool enable, std::string &message)
    {
        if (enable)
            return executeCheat(
                "(() => {"
                "  if (window.__zmws_invTimer) clearInterval(window.__zmws_invTimer);"
                "  const apply = () => {"
                + std::string(kGetHeroes) +
                "    heroes.forEach(h => {"
                "      h.mProp.mLockHp = true;"
                "      h.mSkillFather = true;"
                "      if (h.updateFatherState) h.updateFatherState();"
                "    });"
                "  };"
                "  apply();"
                "  window.__zmws_invTimer = setInterval(() => { try { apply(); }"
                "    catch(e) { " + reportFailure("e") + " } }, 200);"
                "  return 'ok';"
                "})()", message);
        else
            return executeCheat(
                "(() => {"
                "  if (window.__zmws_invTimer) { clearInterval(window.__zmws_invTimer); window.__zmws_invTimer = null; }"
                "  (function() {"
                + std::string(kGetHeroes) +
                "    heroes.forEach(h => {"
                "      h.mProp.mLockHp = false;"
                "      h.mSkillFather = false;"
                "      if (h.updateFatherState) h.updateFatherState();"
                "    });"
                "  })();"
                "  return 'ok';"
                "})()", message);
    }

    // ---- Prototype helpers shared by damage-multiplier ----

    // Finds the entityProp prototype via a live hero instance (requires being in
    // battle on first call) and caches it on window.__zmws_entityPropProto.
    static constexpr const char *kGetOrFindProto =
        "  const proto = window.__zmws_entityPropProto || (() => {"
        "    const cls = (n) => cc.js.getClassByName(n);"
        "    const sc = cc.director.getScene();"
        "    if (!sc) return null;"
        "    const fs = sc.getComponentInChildren(cls('fightScene'));"
        "    if (!fs || !fs.mGameLogic) return null;"
        "    const h0 = fs.mGameLogic.getMainPlayer(0);"
        "    return (h0 && h0.mProp) ? h0.mProp.constructor.prototype : null;"
        "  })();"
        "  if (!proto) return 'fail: Please enable this in battle first.';"
        "  window.__zmws_entityPropProto = proto;";

    // Patches countHp to multiply incoming damage only for player hero entities.
    // Checks window.__zmws_heroSet (a WeakSet of hero mProp instances, maintained
    // by a separate interval) so enemies sharing the same prototype are unaffected.
    // Idempotent: no-op if the patch is already installed.
    static constexpr const char *kInstallCountHpPatch =
        "  if (!proto.__zmws_origCountHp) {"
        "    proto.__zmws_origCountHp = proto.countHp;"
        "    proto.countHp = function(e) {"
        "      if (e < 0) {"
        "        const m = window.__zmws_dmgMult;"
        "        if (m && m !== 1 && window.__zmws_heroSet && window.__zmws_heroSet.has(this))"
        "          e *= m;"
        "      }"
        "      return this.__zmws_origCountHp(e);"
        "    };"
        "  }";

    // Restores the original countHp when the multiplier var is cleared.
    static constexpr const char *kMaybeUninstallPatch =
        "  if (!window.__zmws_dmgMult) {"
        "    const _p = window.__zmws_entityPropProto;"
        "    if (_p && _p.__zmws_origCountHp) {"
        "      _p.countHp = _p.__zmws_origCountHp;"
        "      delete _p.__zmws_origCountHp;"
        "    }"
        "    delete window.__zmws_entityPropProto;"
        "  }";

    // ---- Cheat functions ----

    // Multiplies damage received by player heroes only.
    // A 500ms interval keeps window.__zmws_heroSet current so the countHp patch
    // can distinguish hero mProp instances from enemy ones. First enable must be
    // done in battle (proto discovery requires a live hero); subsequent
    // enables/disables work from any scene.
    bool toggleDamageReceivedMultiplier(bool enable, const std::string &multiplier, std::string &message)
    {
        if (enable)
            return executeCheat(
                "(() => {"
                "  const val = parseFloat('" + multiplier + "');"
                "  if (isNaN(val) || val < 1) return 'fail: The multiplier must be at least 1.';"
                + std::string(kGetOrFindProto) +
                "  const updateHeroSet = () => {"
                "    const _cls = (n) => cc.js.getClassByName(n);"
                "    const _sc = cc.director.getScene();"
                "    if (!_sc) return;"
                "    const _fs = _sc.getComponentInChildren(_cls('fightScene'));"
                "    if (!_fs || !_fs.mGameLogic) return;"
                "    const hs = new WeakSet();"
                "    for (let i = 0; i < 8; i++) {"
                "      const h = _fs.mGameLogic.getMainPlayer(i);"
                "      if (!h || !h.mProp) break;"
                "      hs.add(h.mProp);"
                "    }"
                "    window.__zmws_heroSet = hs;"
                "  };"
                "  updateHeroSet();"
                + std::string(kInstallCountHpPatch) +
                "  window.__zmws_dmgMult = val;"
                "  if (window.__zmws_dmgHeroTimer) clearInterval(window.__zmws_dmgHeroTimer);"
                "  window.__zmws_dmgHeroTimer = setInterval(() => { try { updateHeroSet(); }"
                "    catch(e) { " + reportFailure("e") + " } }, 500);"
                "  return 'ok';"
                "})()", message);
        else
            return executeCheat(
                "(() => {"
                "  delete window.__zmws_dmgMult;"
                "  if (window.__zmws_dmgHeroTimer) { clearInterval(window.__zmws_dmgHeroTimer); window.__zmws_dmgHeroTimer = null; }"
                "  delete window.__zmws_heroSet;"
                + std::string(kMaybeUninstallPatch) +
                "  return 'ok';"
                "})()", message);
    }

    // Boosts each hero's base ATK by the given multiplier via a 200ms interval.
    // Enemies use a separate damage class (entityDamage), so boosting hero ATK is the
    // correct way to increase player outgoing damage.
    // The base is the raw stat, mData.atk, which the game keeps encoded (battleUtil.decode reads
    // it). getAtk() is no base: it adds equipment and buffs on top of the raw stat, so writing a
    // multiple of it back through setAtk counted them twice, and the restore left ATK inflated.
    // setAtk also refreshes the hero's stat signature (updateSign).
    // The raw base is kept in a WeakMap on first encounter and restored on turning off.
    bool toggleAttackDamageMultiplier(bool enable, const std::string &multiplier, std::string &message)
    {
        if (enable)
            return executeCheat(
                "(() => {"
                "  const mult = parseFloat('" + multiplier + "');"
                "  if (isNaN(mult) || mult < 1) return 'fail: The multiplier must be at least 1.';"
                "  const util = window.battleUtil;"
                "  if (!util || typeof util.decode !== 'function')"
                "    return 'fail: Not found in this version of the game: battleUtil.decode';"
                "  if (window.__zmws_atkTimer) clearInterval(window.__zmws_atkTimer);"
                "  if (!window.__zmws_heroBaseAtk) window.__zmws_heroBaseAtk = new WeakMap();"
                "  window.__zmws_atkMult = mult;"
                "  const apply = () => {"
                + std::string(kGetHeroes) +
                "    heroes.forEach(h => {"
                "      const mp = h.mProp;"
                "      if (!window.__zmws_heroBaseAtk.has(mp))"
                "        window.__zmws_heroBaseAtk.set(mp, util.decode(mp.mData.atk));"
                "      mp.setAtk(window.__zmws_heroBaseAtk.get(mp) * window.__zmws_atkMult);"
                "    });"
                "  };"
                "  apply();"
                "  window.__zmws_atkTimer = setInterval(() => { try { apply(); }"
                "    catch(e) { " + reportFailure("e") + " } }, 200);"
                "  return 'ok';"
                "})()", message);
        else
            return executeCheat(
                "(() => {"
                "  if (window.__zmws_atkTimer) { clearInterval(window.__zmws_atkTimer); window.__zmws_atkTimer = null; }"
                "  (function() {"
                + std::string(kGetHeroes) +
                "    if (window.__zmws_heroBaseAtk) {"
                "      heroes.forEach(h => {"
                "        const base = window.__zmws_heroBaseAtk.get(h.mProp);"
                "        if (base != null) h.mProp.setAtk(base);"
                "      });"
                "    }"
                "  })();"
                "  delete window.__zmws_heroBaseAtk;"
                "  delete window.__zmws_atkMult;"
                "  return 'ok';"
                "})()", message);
    }
};
