// trainer.h
#pragma once

#include <array>
#include <chrono>
#include <deque>
#include <optional>
#include <utility>

#include "TrainerBase.h"

// Angry Birds Space 2.1.0 (Steam). Native x86 on Rovio's own engine, with the game itself written
// in Lua 5.1 (precompiled scripts in data/, lua_Number a float). The .exe is wrapped by Steam DRM,
// so its code is only readable in the running game; every site below was found and proven live with
// the native discovery pipeline - see docs/native_trainer_discovery.md.
//
// Every cheat is a short Lua script, run by the game's own Lua state on the game's main thread, so
// it goes through the same functions the game's scripts call. One hook carries them all: the
// per-frame call into the scripts' update function. Its cave runs whatever script the trainer left
// in it, the way the game would run a chunk of its own (luaL_loadbuffer, lua_pcall), and keeps what
// the script returned: "OK", or the reason it refused.
//
// The game stops running frames while it is not the focused window, and the trainer has the focus
// whenever it is clicked. So a script the game has not run within PICKUP_WAIT is answered OK at
// once and runs when the game resumes; a refusal then reaches the user through takePayloadEvents(),
// as the alert of the click it belongs to. Scripts clicked meanwhile wait their turn.
class Trainer : public TrainerBase
{
public:
    Trainer() : TrainerBase(L"AngryBirdsSpace.exe") {} // x86

    /// A script still in the cave when the trainer closes must not run into freed memory.
    ~Trainer() override { stopRunner(); }

    static inline const wchar_t *moduleName = L"AngryBirdsSpace.exe";

    // Complete Level with 3 Stars: destroys what the level is won by, and sets quadClick, the
    // game's own flag for scoring a won level at its three-star score
    // (getLevelStarScoreLimit(level, 3)). Most levels are won by their goals, the pigs
    // (levelGoals); a MissileCommander level is won by its spawners instead. destroyObject only
    // marks an object, and the physics step removes it, so the level ends when the game is next
    // running - after an unpause, if the trainer's click paused it.
    //
    // The game applies quadClick only while it counts the birds left over, and the skip button
    // shown during that count (menu/GameHud.lua, SKIP_TO_LEVEL_END) jumps straight to
    // gotoLevelEnding with the real score. So the script also puts a wrapper around
    // gotoLevelEnding, the one call every ending goes through, that applies the flag there too:
    // the level's score becomes its real one (updateScore adds up scoreTable) or the three-star
    // score, whichever is higher. The wrapper is installed once per game run and does nothing
    // unless quadClick is set, which the game clears whenever a level loads.
    //
    // Explode Pigs hits each target in turn, left to right, with the blast TNT and the Firebomb
    // Bird make (makeExplosion): the blocks around it are pushed and damaged - each blast's force,
    // reach and damage are random - and anything in the blast scores as it would in play. A pig's
    // definition skips the blast's particles (ignoreParticles), so the script adds them. The hits
    // are queued as game events (addEventCall, the game's own delayed calls) a moment apart, so
    // they play out in game time; each skips its target if a blast has already finished it, or if
    // the level has been restarted since (the object in its place is no longer the one queued).
    bool completeLevel(bool explode, std::string &message)
    {
        const std::string script = std::string("local explode = ") + (explode ? "true" : "false") + "\n" + R"LUA(
local mode = isInGameMode and isInGameMode() and objects and objects.levelMode
if not mode then return "Please start a level first." end
if levelCompleted or levelFailed then return "The level has already ended." end
local mc = level_modes and level_modes.MissileCommander
local targets = (mc and mode.isCompleted == mc.isCompleted) and objects.spawners or levelGoals
local hits = {}
for name in pairs(targets or {}) do
  local obj = objects.world[name]
  if obj and not deadBlocks[name] then hits[#hits + 1] = {name = name, obj = obj} end
end
if gotoLevelEnding ~= gcm_gotoLevelEnding then
  local original = gotoLevelEnding
  gcm_gotoLevelEnding = function(...)
    if quadClick == true and levelCompleted then
      updateScore(0)
      score = math.max(score, getLevelStarScoreLimit(levelName, 3))
    end
    return original(...)
  end
  gotoLevelEnding = gcm_gotoLevelEnding
end
quadClick = true
if not explode then
  for _, hit in ipairs(hits) do destroyObject(hit.name, false) end
  return "OK"
end
local function standing(hit) return objects.world[hit.name] == hit.obj and not deadBlocks[hit.name] end
actions.gcm_explode = {params = {}, action = function(hit)
  if not standing(hit) then return end
  pcall(function()
    local r = math.random
    makeExplosion(hit.obj, {explosionRadius = 7 + 3 * r(), explosionForce = 6000 + 8000 * r(),
      explosionDamageRadius = 4 + 3 * r(), explosionDamage = 60 + 120 * r()}, getAudioName("tnt_explodes"))
    addParticles(hit.name, "explosionBuff", 1)
    addParticles(hit.name, "explosion", 1)
  end)
  if standing(hit) then destroyObject(hit.name, false) end
end}
table.sort(hits, function(a, b) return (a.obj.x or 0) < (b.obj.x or 0) end)
local step = math.min(0.25, 2 / math.max(#hits, 1))
for i, hit in ipairs(hits) do addEventCall("gcm_explode", hit, (i - 1) * step) end
return "OK"
)LUA";
        return runScript(script, message);
    }

    // Add Bird: slingshot.addBirdToSlingshot, the function the game puts a new bird on the slingshot
    // with. The bird there jumps down and waits on the ground to be shot next. It refuses while a
    // bird is still on its way to the slingshot, and in a level without one.
    bool addBird(int row, std::string &message)
    {
        if (row < 1 || row > static_cast<int>(BIRDS.size()))
        {
            message = "Pick a bird from the list.";
            return false;
        }

        const std::string script = std::string("local def = \"") + BIRDS[row - 1].definition + "\"\n" + R"LUA(
if not (isInGameMode and isInGameMode()) or not objects or not objects.levelMode then return "Please start a level first." end
if not (blockTable and blockTable.blocks and blockTable.blocks[def]) then return "Unknown bird: " .. def end
if objects.levelMode.usesSlingshot and not objects.levelMode:usesSlingshot() then return "This level has no slingshot." end
if levelCompleted or levelFailed then return "The level has already ended." end
if slingshot.removingBird or slingshot.birdToSlingshotBirdName then return "Wait until the bird is on the slingshot." end
if not slingshot.addBirdToSlingshot(def) then return "Wait until the next bird is on the slingshot." end
return "OK"
)LUA";
        return runScript(script, message);
    }

    /// Feeds the bird table: one row per line, '>'-separated. The birds are the game's own bird
    /// definitions, fixed in its scripts, so there is nothing to ask the game for.
    bool birdList(std::string &rows, std::string &)
    {
        for (size_t i = 0; i < BIRDS.size(); ++i)
            rows += std::to_string(i + 1) + ">" + BIRDS[i].name + "\n";
        return true;
    }

    // Set Highscore: the best score of the level being played - highscores[level], where the game
    // keeps it, under the level's name plus "M" in the mirror world. The entry is made the way the
    // game makes one on a first completion, the file saved with the game's own saveLuaFile, and the
    // HUD's best score updated unless it shows something else. Only the score changes: which levels
    // are unlocked is kept elsewhere.
    bool setHighscore(int value, std::string &message)
    {
        if (value < 0 || value > MAX_HIGHSCORE)
        {
            message = "The high score must be between 0 and 9,999,999.";
            return false;
        }

        const std::string script = "local value = " + std::to_string(value) + "\n" + R"LUA(
if not (isInGameMode and isInGameMode() and objects and objects.levelMode) then return "Please start a level first." end
local key = levelName .. ((mirrorWorldHandler and mirrorWorldHandler.mirror) and "M" or "")
local entry = highscores[key]
if not entry then
  entry = {score = 0, powerUpScore = 0, completedWithBirds = 0, completedWithEagle = 0, completedWithPowerups = 0}
  highscores[key] = entry
end
local old = entry.score or 0
entry.score = value
saveLuaFile("highscores.lua", "highscores")
local hud = GameSystem.menuManager:getRoot():getChild("gameHud")
if hud and hud.highscore == old then
  hud.highscore = value
  local label = hud:getChild("highscore")
  if label then label:setText(string.format("%d", value)) end
end
return "OK"
)LUA";
        return runScript(script, message);
    }

    // Power-ups & Space Eagle: the mobile game's power-ups (flock, antenna egg, inflate, wingman)
    // and its Space Eagle, which the PC build has in its scripts but hides. options.lua sets
    // g_iapEnabled = false, and powerups.arePowerUpsEnabled() answers false without it; the eagle
    // button is drawn only while there are eagles (SettingsWrapper:isMightyEagleEnabled(),
    // availableEagles > 0); and every way to get either - the shop, rewards, the first-run gift -
    // goes through the store. Normal play on PC never unlocks them.
    //
    // Switching on raises each power-up count and the eagle count to the amount, never lowers one.
    // The counts live in g_gamePurchasesTable.root and g_eaglePurchasesTable.root, and on Windows the
    // game keeps them only for the run: the PC build's savePurchases skips their files
    // (gamepurchases.lua, eaglepurchases.lua) when isPCVersion(), and the engine's startup load reads
    // those files only when the deviceModel global is not "windows" (AngryBirdsSpace.exe+3E15A). So
    // the script leaves saving to the game, as it does on PC: using one spends it until the game
    // closes, and what a level earns with them (eagle feathers, power-up scores) is saved as play.
    // Switching off only hides them again.
    //
    // The HUD is built when a level loads, so the buttons appear, or go, from the next level start
    // or restart. powerups.lua is loaded again with every level (initializeEventSystem), so its gate
    // is wrapped again after each load; the wrapper lets it see g_iapEnabled for the call, keeping
    // its other checks (levels that disable power-ups, the mirror world). The eagle's gate is
    // wrapped to answer false while off, so eagles left over do not show then either.
    //
    // With a count at 0, a click on the empty power-up or eagle goes to the store page in the
    // game's scripts (GameScene.eventTriggered), whose code the PC build never loads. The script
    // wraps that handler so such a click does nothing - the same conditions, the store branch only.
    bool togglePowerUps(bool enable, int amount, std::string &message)
    {
        if (enable && (amount < 0 || amount > MAX_CONSUMABLES))
        {
            message = "The amount must be between 0 and 999.";
            return false;
        }

        const std::string script = std::string("local on, amount = ") + (enable ? "true" : "false") + ", " +
                                   std::to_string(amount) + "\n" + R"LUA(
local g = gcm_powerups
if not g then
  if not on then return "OK" end
  g = {}
  gcm_powerups = g
end
g.on = on
if not on then return "OK" end
if not (powerups and powerups.powerUps and GameScene and g_eaglePurchasesTable) then return "Please wait until the game has loaded." end
local sw = SettingsWrapper
function g.patch()
  local p = powerups
  if not p or not p.arePowerUpsEnabled or p.arePowerUpsEnabled == g.gate then return end
  local original = p.arePowerUpsEnabled
  g.gate = function(...)
    if not g.on then return original(...) end
    local iap = g_iapEnabled
    g_iapEnabled = true
    local ok, result = pcall(original, ...)
    g_iapEnabled = iap
    if not ok then error(result, 0) end
    return result
  end
  p.arePowerUpsEnabled = g.gate
end
if initializeEventSystem ~= g.init then
  local original = initializeEventSystem
  g.init = function(...) local r = {original(...)} g.patch() return unpack(r) end
  initializeEventSystem = g.init
end
g.patch()
if sw.isMightyEagleEnabled ~= g.eagle then
  local original = sw.isMightyEagleEnabled
  g.eagle = function(...)
    if g.on then return original(...) end
    return false
  end
  sw.isMightyEagleEnabled = g.eagle
end
if GameScene.eventTriggered ~= g.events then
  local original = GameScene.eventTriggered
  local function store(e)
    local level = getLevelMetadata(levelName) or {}
    if e.id == events.EID_POWERUP_CLICKED then
      return not levelFailed and sw:getPowerUpAmount(e.powerUpName) <= 0 and level.powerupTutorial ~= e.powerUpName
    elseif e.id == events.EID_MIGHTY_EAGLE_BUTTON_CLICKED and e.from == "INGAME" then
      local episode = getEpisodeMetadata(currentFolder) or {}
      local left = sw:getMEAmount() - (numMightyEaglesCalled or 0) + (numMightyEaglesShot or 0)
      return left <= 0 and not level.unlimitedEagle and not episode.unlimitedEagle
    end
    return false
  end
  g.events = function(self, e, ...)
    if type(e) == "table" then
      local ok, blocked = pcall(store, e)
      if ok and blocked then return end
    end
    return original(self, e, ...)
  end
  GameScene.eventTriggered = g.events
end
for name in pairs(powerups.powerUps) do
  if sw:getPowerUpAmount(name) < amount then sw:setPowerUpAmount(name, amount) end
end
local eagles = sw:getMEAmount()
if eagles < amount then sw:addMightyEagles(amount - eagles) end
return "OK"
)LUA";
        return runScript(script, message);
    }

    /// What a script the game ran after its click was answered said, when it refused. Hides
    /// TrainerBase's, which reads a payload this trainer does not have.
    std::vector<PayloadEvent> takePayloadEvents()
    {
        if (isActive(RUNNER))
            pump();
        return std::exchange(lateFailures, {});
    }

protected:
    // The runner, and the scripts waiting for it, go with the game.
    void detach() override
    {
        stopRunner();
        TrainerBase::detach();
    }

private:
    // The frame's call into the game scripts' update function, once its two arguments (the frame
    // time) have been pushed: mov ecx,[esi+0C] / push edi / push 2 / call - the hook replaces the
    // first six bytes. [esi+0C] is the script host and [[esi+0C]+0C] its lua_State. The function and
    // its arguments are on the Lua stack then; the cave runs its script above them and puts the top
    // back where it was.
    static inline const char *SIG_UPDATE_CALL = "D9 1C 24 E8 ?? ?? ?? ?? 8B 4E 0C 57 6A 02 E8";
    static constexpr size_t UPDATE_CALL_OFFSET = 8;
    static constexpr size_t UPDATE_CALL_LENGTH = 6;

    // The Lua 5.1 API functions the cave calls, all cdecl.
    static inline const char *SIG_LUA_GETTOP = "55 8B EC 8B 4D 08 8B 41 08 2B 41 0C C1 F8 03 5D C3";
    static inline const char *SIG_LUA_SETTOP = "55 8B EC 8B 4D 0C 8B 45 08 85 C9 78 38 8B 50 0C 03 C9 03 C9 03 C9 03 D1";
    static inline const char *SIG_LUA_TOLSTRING = "55 8B EC 56 8B 75 08 57 8B 7D 0C 8B CF 8B D6 E8 ?? ?? ?? ?? 83 78 04 04 74 3E 50 56 E8";
    static inline const char *SIG_LUA_PCALL = "55 8B EC 8B 4D 14 83 EC 08 56 8B 75 08 85 C9 75 04 33 C9 EB 0C 8B D6 E8 ?? ?? ?? ?? 2B 46 20";
    static inline const char *SIG_LUAL_LOADBUFFER = "55 8B EC 83 EC 08 8B 45 0C 8B 55 14 8B 4D 10 52 89 45 F8 8D 45 F8 50 89 4D FC 8B 4D 08 68 ?? ?? ?? ?? 51 E8";

    static inline const std::string RUNNER = "LuaRunner";

    // The cave is one 4 KB page: its code, then the script it runs and the reply it keeps.
    static constexpr size_t SCRIPT_SIZE = 3072;
    static constexpr size_t REPLY_SIZE = 256;

    static constexpr auto PICKUP_WAIT = std::chrono::milliseconds(300);

    // The game saves scores as Lua numbers, which are floats here and written with 7 significant
    // digits: anything above 9,999,999 would come back from the save rounded.
    static constexpr int MAX_HIGHSCORE = 9999999;

    // The most Power-ups & Space Eagle gives of each. The game's own unlimitedPowerupsEnabled test
    // option gives 500; up to 999 the buttons' counters stay at three digits.
    static constexpr int MAX_CONSUMABLES = 999;

    struct Bird
    {
        const char *definition; // the game's name for it, a key of blockTable.blocks
        const char *name;       // shown in the table, and a translations.json key
    };

    static inline const std::array<Bird, 9> BIRDS = {{
        {"RedBird", "Red Bird"},
        {"SmallBlueBird", "Blue Birds"},
        {"LaserBird", "Lazer Bird"},
        {"BlackBird", "Firebomb Bird"},
        {"IceBird", "Ice Bird"},
        {"GlobeBird", "Globe Bird"},
        {"RedBigBird", "Terence"},
        {"WingmanBird", "Wingman"},
        {"BirdAntennaEgg", "Space Egg"},
    }};

    /// The cave's data, where the game instance has it.
    struct Runner
    {
        uintptr_t site = 0;         // the hooked call
        std::vector<BYTE> original; // the bytes the hook's jump replaced
        uintptr_t pending = 0;      // the id of the script to run next; the cave clears it on pickup
        uintptr_t busy = 0;         // the id of the script running, 0 between scripts
        uintptr_t done = 0;         // the id of the last script run
        uintptr_t length = 0;
        uintptr_t reply = 0;
        uintptr_t script = 0;
    };

    struct Request
    {
        uint32_t id;
        uint64_t origin; // the click it was made for
        std::string script;
    };

    Runner runner;
    uint32_t lastId = 0;
    std::optional<Request> inflight; // handed to the game, not yet run
    std::deque<Request> queued;      // clicked while one was in flight
    std::vector<PayloadEvent> lateFailures;

    /// Runs script on the game's main thread. Answers with what it returned when the game runs it
    /// within PICKUP_WAIT; otherwise answers OK and leaves it to run when the game resumes.
    bool runScript(const std::string &script, std::string &message)
    {
        message.clear();
        if (script.size() > SCRIPT_SIZE)
        {
            std::cerr << "[!] The cheat's script is " << script.size() << " bytes; the cave holds " << SCRIPT_SIZE << ".\n";
            return false;
        }
        if (!installRunner())
            return false;

        pump();
        Request request{++lastId, callOrigin, script};
        if (inflight || !queued.empty())
        {
            queued.push_back(std::move(request));
            return true;
        }
        if (!send(request))
            return false;

        const auto deadline = std::chrono::steady_clock::now() + PICKUP_WAIT;
        do
        {
            uint32_t done = 0;
            if (readMemory(runner.done, done) && done == request.id)
            {
                inflight.reset();
                const std::string reply = readReply();
                if (reply == "OK")
                    return true;
                message = reply;
                return false;
            }
            Sleep(10);
        } while (std::chrono::steady_clock::now() < deadline);

        std::cout << "[~] The game is not running frames; the cheat runs when it resumes.\n";
        return true;
    }

    /// Hands a script to the cave.
    bool send(const Request &request)
    {
        const uint32_t length = static_cast<uint32_t>(request.script.size());
        if (!writeBytes(runner.script, request.script.data(), length) || !writeMemory(runner.length, length) ||
            !writeMemory(runner.pending, request.id))
        {
            std::cerr << "[!] Could not hand the cheat's script to the game.\n";
            return false;
        }
        inflight = request;
        return true;
    }

    /// Collects the script in flight once the game has run it, and hands over the next one.
    void pump()
    {
        if (inflight)
        {
            uint32_t done = 0;
            if (!readMemory(runner.done, done) || done != inflight->id)
                return;
            const std::string reply = readReply();
            if (reply != "OK")
                lateFailures.push_back({true, inflight->origin, reply});
            inflight.reset();
        }

        while (!inflight && !queued.empty())
        {
            Request next = std::move(queued.front());
            queued.pop_front();
            if (!send(next))
                lateFailures.push_back({true, next.origin, "Could not hand the cheat's script to the game."});
        }
    }

    std::string readReply()
    {
        char text[REPLY_SIZE] = {};
        if (!readBytes(runner.reply, text, REPLY_SIZE))
            return "Could not read the game's answer.";
        return std::string(text, strnlen(text, REPLY_SIZE));
    }

    /// Hooks the per-frame update call, once per game instance.
    bool installRunner()
    {
        if (isActive(RUNNER))
            return true;

        const uintptr_t gettop = findCode(CodeSite::aob(moduleName, SIG_LUA_GETTOP));
        const uintptr_t settop = findCode(CodeSite::aob(moduleName, SIG_LUA_SETTOP));
        const uintptr_t tolstring = findCode(CodeSite::aob(moduleName, SIG_LUA_TOLSTRING));
        const uintptr_t pcall = findCode(CodeSite::aob(moduleName, SIG_LUA_PCALL));
        const uintptr_t loadbuffer = findCode(CodeSite::aob(moduleName, SIG_LUAL_LOADBUFFER));
        if (!gettop || !settop || !tolstring || !pcall || !loadbuffer)
            return false;

        Runner installed;
        const bool hooked = hookCode(RUNNER, CodeSite::aob(moduleName, SIG_UPDATE_CALL, UPDATE_CALL_OFFSET), UPDATE_CALL_LENGTH,
                                     [&](CaveBuilder &cave)
                                     {
                                         using J = CaveBuilder::Jcc;
                                         installed.site = cave.hookAddress();
                                         installed.original = cave.originalBytes();

                                         cave.bytes({0x60, 0x9C})                                        // pushad / pushfd
                                             .bytes({0xA1}).address("pending")                           // mov eax,[pending]
                                             .bytes({0x85, 0xC0}).jumpTo(J::E, "skip")                   // test eax,eax / je skip
                                             .bytes({0xA3}).address("busy")                              // mov [busy],eax
                                             .bytes({0xC7, 0x05}).address("pending").value<uint32_t>(0)  // mov dword ptr [pending],0
                                             .bytes({0x8B, 0x4E, 0x0C})                                  // mov ecx,[esi+0C]
                                             .bytes({0x8B, 0x59, 0x0C})                                  // mov ebx,[ecx+0C]      the lua_State
                                             .bytes({0x53}).call(gettop).bytes({0x83, 0xC4, 0x04})       // lua_gettop(L)
                                             .bytes({0x8B, 0xF8})                                        // mov edi,eax           the top to restore
                                             .bytes({0x68}).address("chunkName")                         // push chunkName
                                             .bytes({0xFF, 0x35}).address("length")                      // push [length]
                                             .bytes({0x68}).address("script")                            // push script
                                             .bytes({0x53}).call(loadbuffer).bytes({0x83, 0xC4, 0x10})   // luaL_loadbuffer(L, script, length, chunkName)
                                             .bytes({0x85, 0xC0}).jumpTo(J::NE, "result")                // a syntax error is the result
                                             .bytes({0x6A, 0x00, 0x6A, 0x01, 0x6A, 0x00, 0x53})
                                             .call(pcall).bytes({0x83, 0xC4, 0x10})                      // lua_pcall(L, 0, 1, 0)
                                             .label("result")
                                             .bytes({0x6A, 0x00, 0x6A, 0xFF, 0x53})
                                             .call(tolstring).bytes({0x83, 0xC4, 0x0C})                  // lua_tolstring(L, -1, NULL)
                                             .bytes({0xBA}).address("reply")                             // mov edx,reply
                                             .bytes({0xB9}).value<uint32_t>(REPLY_SIZE - 1)              // mov ecx,REPLY_SIZE-1
                                             .bytes({0x85, 0xC0}).jumpTo(J::E, "terminate")              // not a string: an empty reply
                                             .bytes({0x8B, 0xF0})                                        // mov esi,eax
                                             .label("copy")
                                             .bytes({0x8A, 0x06})                                        // mov al,[esi]
                                             .bytes({0x84, 0xC0}).jumpTo(J::E, "terminate")              // test al,al
                                             .bytes({0x88, 0x02, 0x46, 0x42, 0x49})                      // mov [edx],al / inc esi / inc edx / dec ecx
                                             .jumpTo(J::NE, "copy")
                                             .label("terminate")
                                             .bytes({0xC6, 0x02, 0x00})                                  // mov byte ptr [edx],0
                                             .bytes({0x57, 0x53}).call(settop).bytes({0x83, 0xC4, 0x08}) // lua_settop(L, top)
                                             .bytes({0xA1}).address("busy")                              // mov eax,[busy]
                                             .bytes({0xA3}).address("done")                              // mov [done],eax
                                             .bytes({0xC7, 0x05}).address("busy").value<uint32_t>(0)     // mov dword ptr [busy],0
                                             .label("skip")
                                             .bytes({0x9D, 0x61})                                        // popfd / popad
                                             .original()
                                             .jmpBack();

                                         // The flags the trainer and the game both write sit on 4-byte
                                         // boundaries, so neither ever reads half of one.
                                         cave.label("codeEnd");
                                         for (size_t at = cave.labelOffset("codeEnd"); at % 4; ++at)
                                             cave.value<BYTE>(0xCC);
                                         cave.label("pending").value<uint32_t>(0)
                                             .label("busy").value<uint32_t>(0)
                                             .label("done").value<uint32_t>(0)
                                             .label("length").value<uint32_t>(0)
                                             .label("chunkName").bytes({'=', 'g', 'c', 'm', 0})
                                             .label("reply").bytes(std::vector<BYTE>(REPLY_SIZE, 0))
                                             .label("script").bytes(std::vector<BYTE>(SCRIPT_SIZE, 0));
                                     });
        if (!hooked)
            return false;

        installed.pending = caveLabelAddress(RUNNER, "pending");
        installed.busy = caveLabelAddress(RUNNER, "busy");
        installed.done = caveLabelAddress(RUNNER, "done");
        installed.length = caveLabelAddress(RUNNER, "length");
        installed.reply = caveLabelAddress(RUNNER, "reply");
        installed.script = caveLabelAddress(RUNNER, "script");
        runner = std::move(installed);
        return true;
    }

    /// Takes the hook out of the frame and waits for a script already running to finish, so that
    /// TrainerBase frees the cave with no frame inside it. A script not yet picked up never runs.
    void stopRunner()
    {
        if (isActive(RUNNER) && hProcess && WaitForSingleObject(hProcess, 0) == WAIT_TIMEOUT)
        {
            writeMemory(runner.pending, uint32_t{0});
            if (writeBytes(runner.site, runner.original.data(), runner.original.size()))
                FlushInstructionCache(hProcess, reinterpret_cast<LPCVOID>(runner.site), runner.original.size());

            Sleep(50); // a frame that had just jumped in leaves, or marks itself busy
            for (int i = 0; i < 40; ++i)
            {
                uint32_t busy = 0;
                if (!readMemory(runner.busy, busy) || busy == 0)
                    break;
                Sleep(50);
            }
        }

        runner = {};
        inflight.reset();
        queued.clear();
        lateFailures.clear();
    }
};
