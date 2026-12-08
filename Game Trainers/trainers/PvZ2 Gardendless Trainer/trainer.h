// trainer.h
// PvZ2 Gardendless Trainer — Game-specific cheat functions.
// Uses CDPBase for CDP communication with the Tauri/WebView2 game.
//
// Every script works through the game's own Cocos components and modules, by the names the game
// gives them (cc.js.getClassByName, System.get('chunks:///_virtual/<Module>.ts')), checked against
// the game's code in 0.16.31. A component's static `component` outlives its scene, so a script
// takes one only while it is still valid (isValid), and the scene itself can be null between
// scenes.
//
// The game shows a second page beside its own, cloud.html ("Nest · GP-Next"), which has no Cocos;
// DevTools often lists it first. Only the page with the engine's `cc` is taken for the game.
#pragma once

#include "CDPBase.h"

class Trainer : public CDPBase
{
public:
    Trainer() : CDPBase("pvz2_gardenless_trainer", CDPLaunchMethod::WebView2EnvVar)
    {
        setGamePageTest("typeof cc === 'object'");
    }
    ~Trainer() override = default;

    // Shared by the scripts below: class lookup, the current scene, a component that is still alive,
    // the player's data, and a typed number - passed in as text, since "010" written into a
    // script as a literal would be octal.
    static constexpr const char *kCommon =
        "  const cls = (n) => cc.js.getClassByName(n);"
        "  const scene = cc.director.getScene();"
        "  const inScene = (n) => scene ? scene.getComponentInChildren(cls(n)) : null;"
        "  const live = (c) => (c && c.isValid) ? c : null;"
        "  const APP = System.get('chunks:///_virtual/PlayerProperties.ts').AllPlayerProperties;"
        "  const num = (s) => {"
        "    const n = Number(s);"
        "    if (!Number.isFinite(n)) throw new Error('Invalid amount.');"
        "    return Math.trunc(n);"
        "  };";

    // ============================================================
    // Cheat Functions — In-Level
    // ============================================================

    bool instantWin(std::string &message)
    {
        return executeCheat(
            "(() => {" + std::string(kCommon) +
            "  const lc = inScene('levelController');"
            "  if (!lc) return 'fail: Please use this in a level.';"
            "  if (!lc.gameStarted) return 'fail: Please start the level first.';"
            "  lc.victory(lc.prizeSpawnWP);"
            "  return 'ok';"
            "})()", message);
    }

    bool setSun(const std::string &amount, std::string &message)
    {
        return executeCheat(
            "(() => {" + std::string(kCommon) +
            "  const c = live(cls('SunCount').component);"
            "  if (!c || !inScene('levelController')) return 'fail: Please use this in a level.';"
            "  c.setSunCount(num('" + amount + "'));"
            "  return 'ok';"
            "})()", message);
    }

    bool setPlantFood(const std::string &count, std::string &message)
    {
        return executeCheat(
            "(() => {" + std::string(kCommon) +
            "  const pf = live(cls('PlantFoodCount').component);"
            "  if (!pf || !inScene('levelController')) return 'fail: Please use this in a level.';"
            "  pf.setPlantFoodNum(num('" + count + "'));"
            "  return 'ok';"
            "})()", message);
    }

    bool killAllZombies(std::string &message)
    {
        return executeCheat(
            "(() => {" + std::string(kCommon) +
            "  const cm = inScene('CharacterManager');"
            "  if (!cm || !cm.zombiePool) return 'fail: Please use this in a level.';"
            "  let c = 0;"
            "  cm.zombiePool.concat().forEach(z => {"
            "    if (z.isAlive()) { z.playDie(); c++; }"
            "  });"
            "  return 'killed ' + c;"
            "})()", message);
    }

    // The plant selection screen, while the level waits for the player to start it.
    static constexpr const char *kSelectionScreen =
        "  const lc = inScene('levelController');"
        "  const cards = live(cls('Cards').component);"
        "  const sc = cards ? live(cards.seedChooser) : null;"
        "  if (!lc || lc.gameStarted || !sc || !sc.node.activeInHierarchy)"
        "    return 'fail: Please use this on the plant selection screen.';";

    // Lays every plant in the chooser and lets the player pick any of them, as the game does for a
    // level that unlocks all plants. The chooser is rebuilt in place - the game pools the chooser
    // node, so a fresh one would come back with its old cards. The player's picks go back to the
    // chooser and are picked again afterwards; cards the level put in the seed bank stay.
    bool unlockAllPlants(std::string &message)
    {
        return executeCheat(
            "(() => {" + std::string(kCommon) + kSelectionScreen +
            "  if (sc.locked) return 'fail: This level uses a fixed set of plants.';"
            "  const picked = cards.CurrentPlantTypes;"
            "  cards.spliceAllCards();"
            "  const kept = cards.CurrentPlantTypes;"
            "  lc.UnlockAll = true;"
            "  sc.CFs.forEach(cf => { if (cf.node !== sc.ca0.node) cf.node.destroy(); });"
            "  sc.ca0.node.off(cc.Node.EventType.TOUCH_END);"
            "  sc.ca0.chosen = false;"
            "  sc.ca0.disallowed = 0;"
            "  sc.imitatorSlot.parent.active = false;"
            "  sc.CFs.length = 0;"
            "  cards.fromCards.length = 0;"
            "  cards.plantsCanBeChosen = null;"
            "  sc.currentPlantTypes = null;"
            "  sc.layCards();"
            "  sc.CFs.forEach(cf => {"
            "    cards.judgeAllowed(cf);"
            "    cf.node.on(cc.Node.EventType.TOUCH_END, () => {"
            "      try { if (cards.shown) cards.addCard(cf, false); }"
            "      catch (e) { " + reportFailure("e") + " }"
            "    }, cards);"
            "  });"
            "  kept.forEach(t => {"
            "    const cf = sc.CFs.find(c => c.Type === t && !c.ca.chosen);"
            "    if (cf) { cf.ca.chosen = true; cards.fromCards.push(cf.ca); }"
            "  });"
            "  cards.judgeChoosable();"
            "  cards.addCardByPlantTypeArrayFromSeedbank(picked.filter(t => !kept.includes(t)));"
            "  sc.current_card_index = -1;"
            "  sc.switchPlant(0, sc.ca0.disallowed).catch(e => { " + reportFailure("e") + " });"
            "  return 'ok: ' + sc.CFs.length + ' plants';"
            "})()", message);
    }

    // Sets the boost count of every plant on the selection screen - the chooser's cards and the
    // seed bank's - and shows each card's boosted or plain background.
    bool setPlantBoost(const std::string &amount, std::string &message)
    {
        return executeCheat(
            "(() => {" + std::string(kCommon) + kSelectionScreen +
            "  const Plants = System.get('chunks:///_virtual/Plants.ts').plants;"
            "  const val = num('" + amount + "');"
            "  const cfs = sc.CFs.concat(cards.CFs);"
            "  cfs.forEach(cf => {"
            "    APP.getPlantProgressByID(cf.ID).boost = val;"
            "    cf._PP_BOOSTED = val > 0;"
            "    const bg = Plants.getBGAnm(cf.PF, cf.BOOSTED);"
            "    cf.ca.golden = bg.golden;"
            "    cf.ca.lod = bg.lod;"
            "    cf.ca._bgDB.playAnimation(bg.bg);"
            "  });"
            "  APP.savePP();"
            "  return 'ok: set boost to ' + val + ' for ' + cfs.length + ' cards';"
            "})()", message);
    }

    // ============================================================
    // Cheat Functions — Zen Garden
    // ============================================================
    // The scene sets up every garden when it opens; a garden it has not set up yet is left alone.
    // Plants in a garden are known by their type (a codename such as "peashooter"), not an ID.

    static constexpr const char *kGardens =
        "  const zgs = inScene('zenGardenScene');"
        "  if (!zgs) return 'fail: Please use this in the Zen Garden.';"
        "  const gardens = zgs.ZenGardens.filter(g => g.initialized);"
        "  const FULL = System.get('chunks:///_virtual/ZenGarden.ts').ZenGardenPlantFullTime;";

    // Plants a random obtained plant that suits each free, unlocked slot. Planting this way costs
    // no sprouts: the count is put back afterwards.
    bool plantAllGardenPlants(std::string &message)
    {
        return executeCheat(
            "(() => {" + std::string(kCommon) + kGardens +
            "  const ZG = cls('ZenGarden');"
            "  const types = APP.getObtainedPlantTypes().Types;"
            "  if (!types.length) return 'fail: No plants obtained yet.';"
            "  const sprouts = live(cls('SproutCount').component);"
            "  const before = sprouts ? sprouts.value : null;"
            "  let c = 0;"
            "  try {"
            "    gardens.forEach(g => g.slots.forEach(s => {"
            "      if (s.Locked || s.plant || s.plantAnmControl) return;"
            "      const fit = types.filter(t => ZG.judgePlantableInSlot(s, t));"
            "      if (!fit.length) return;"
            "      s.addPlant(fit[Math.floor(Math.random() * fit.length)], g.ID);"
            "      c++;"
            "    }));"
            "  } finally {"
            "    if (sprouts) sprouts.value = before;"
            "  }"
            "  APP.savePP();"
            "  return 'ok: planted ' + c;"
            "})()", message);
    }

    // Grows every plant to full size at once, with no needs left. Showing the grown plant loads its
    // art, so the layering is put right once every plant is shown.
    bool matureAllGardenPlants(std::string &message)
    {
        return executeCheat(
            "(() => {" + std::string(kCommon) + kGardens +
            "  const shown = [];"
            "  gardens.forEach(g => g.slots.forEach(s => {"
            "    if (!s.plant || s.plant.grownTime >= FULL) return;"
            "    s.plant.grownTime = FULL + 1;"
            "    s.stuck = false;"
            "    if (s.requirePar) { s.requirePar.node.destroy(); s.requirePar = null; }"
            "    if (s.sprout) { s.sprout.node.destroy(); s.sprout = null; }"
            "    if (s.plantAnmControl) { s.plantAnmControl.node.destroy(); s.plantAnmControl = null; }"
            "    shown.push(s.showPlant(g.PlantLayer));"
            "  }));"
            "  APP.savePP();"
            "  Promise.all(shown)"
            "    .then(() => gardens.forEach(g => g.clearSibling()))"
            "    .catch(e => { " + reportFailure("e") + " });"
            "  return 'ok: matured ' + shown.length;"
            "})()", message);
    }

    // Shovels every plant. A grown plant that needs nothing gives its plant a boost, as shoveling it
    // in the game does.
    bool shovelAllGardenPlants(std::string &message)
    {
        return executeCheat(
            "(() => {" + std::string(kCommon) + kGardens +
            "  const Plants = System.get('chunks:///_virtual/Plants.ts').plants;"
            "  let c = 0;"
            "  gardens.forEach(g => g.slots.forEach(s => {"
            "    if (!s.plant) return;"
            "    if (!s.plant.stuck && s.getStage(s.plant.grownTime / FULL) >= 3)"
            "      APP.getPlantProgressByID(Plants.getPlantEnumWithPropByPlantTypes(s.plant.plant).id).boost++;"
            "    s.removePlant();"
            "    c++;"
            "  }));"
            "  APP.savePP();"
            "  return 'ok: shoveled ' + c;"
            "})()", message);
    }

    // ============================================================
    // Cheat Functions — Currency (work from any screen)
    // ============================================================

    // Adds amount to one of the player's currencies, never going below zero. The counter on screen,
    // when there is one, takes the new value and saves it; otherwise the player's data is changed
    // and saved directly, and the next counter to appear shows it.
    bool addCurrency(const char *counter, const char *field, const std::string &amount, std::string &message)
    {
        return executeCheat(
            "(() => {" + std::string(kCommon) +
            "  const player = APP.currentPlayer;"
            "  if (!player) return 'fail: Please wait until the game has loaded.';"
            "  const c = live(cls('" + counter + "').component);"
            "  const now = c ? c.value : (+player." + field + " || 0);"
            "  const next = Math.max(0, now + num('" + amount + "'));"
            "  if (c) c.value = next;"
            "  else { player." + field + " = next; APP.savePP(); }"
            "  return 'ok';"
            "})()", message);
    }

    bool addCoins(const std::string &amount, std::string &message)
    {
        return addCurrency("CoinCount", "coin", amount, message);
    }

    bool addGems(const std::string &amount, std::string &message)
    {
        return addCurrency("GemCount", "gem", amount, message);
    }

    bool addTickets(const std::string &amount, std::string &message)
    {
        return addCurrency("TicketCount", "ticket", amount, message);
    }

    bool addSprouts(const std::string &amount, std::string &message)
    {
        return addCurrency("SproutCount", "sprout", amount, message);
    }

    bool addWorldKeys(const std::string &amount, std::string &message)
    {
        return addCurrency("WorldKeyCount", "worldkey", amount, message);
    }
};
