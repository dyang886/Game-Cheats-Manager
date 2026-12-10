// trainer.h
// Gold Miner: Classic Edition Trainer — Game-specific cheat functions.
//
// The game is a Flash 5 movie run by Ruffle (Rust compiled to WebAssembly) in game.html, a frame of
// an Electron window. It refuses every DevTools switch, so the trainer opens the Node inspector in
// the running game (CDPLaunchMethod::NodeInspector) and reaches the frame through Electron. Nothing
// in the page names Ruffle's WebAssembly instance; collectObjects() finds it, and the scripts work
// on the movie's ActionScript variables in its memory. How all of it was found, and what the game
// checks: docs/game_specifics/gold_miner_classic_internals.md (maintainer only).
//
// Ruffle runs a block of actions from its copy of the SWF each time the block runs, so a block
// rewritten there, at the same length, changes the game's code. The trainer rewrites five and puts
// them back when it closes:
// - Frame 19 of each mode's timer clip, run once a second in a level: the game's own logic, with
//   its decrement a literal (Freeze Time writes 0), and a call to _root.SGRACheck() - with the
//   timer clip as its argument in the two modes whose hook pulls with minerStrength.
// - SGRACheck's body. It is dead code: its only caller is gmDeadSGRALaunch, which nothing calls.
//   It re-sets money, coins and dynamite each second, since a text field bound to a variable shows
//   what ActionScript last set, not what memory holds. And while Set Miner Strength is on, it holds
//   minerStrength at the literal the trainer writes, keeping the game's own value on the timer clip
//   to put back when the cheat is switched off.
// The blocks are made from the game's 2.0 SWF by the generator in the internals doc's appendix
// (--cpp prints kBlocks).
//
// Reusable Saves works in the game's main process (executeMainCheat()), where the wrapper keeps its
// saves. A one-player save is dropped when the first level of the run continued from it starts:
// records-store's save1pDrop, which records-host calls through the module's exports. The trainer
// swaps it for one that keeps the save and marks it unsure. In the modes where saving costs money, a
// Steam stat counts the saves started; the game refuses a sure save the stat has passed, but gives an
// unsure one a new number past the stat, its path for a save made while Steam could not be read. So
// the next Continue works even with the trainer closed, and drops the save again as usual.
//
// Limits the game itself sets:
// - A level's start report (gmLvs) is what a saved run resumes from, and resuming refuses money
//   outside -1e9..2e9, coins outside 0..9999, dynamite outside 0..99 and minerStrength outside
//   10..12. The inputs keep inside the first three. minerStrength is held only from a level's first
//   second, after the report, and the game resets it to 10 between levels.
// - The hook pulls a catch _currentframe + (minerStrength - weight) frames at a time and lands it
//   when it reaches frames 293-316; the pulling clip lives until frame 292. Weights go down to -5,
//   so a step of 24 - minerStrength 19 - is the most that cannot jump past the landing.
#pragma once

#include <algorithm>

#include "CDPBase.h"

class Trainer : public CDPBase
{
public:
    Trainer() : CDPBase("gold_miner_classic_trainer", CDPLaunchMethod::NodeInspector, "3777060")
    {
        setNodeProcessName(L"GoldMiner.exe");
        setGamePageTest("location.pathname.endsWith('/game.html')");
        lib_ = buildLib();
    }

    ~Trainer() override
    {
        // The game's own code back, every held value let go, and saves dropped as usual again.
        std::string ignored;
        if (getGameInstance() != 0)
        {
            executeCheat(lib_ + "__gcm_gmc.restore()", ignored);
            executeMainCheat(std::string(kMainLib) + "__gcm_gmc_main.keep(false)", ignored);
        }
    }

    /// The page went: its switches show off, so the save cheat, which lives on in the main process
    /// while the game runs, goes off too.
    void detach() override
    {
        if (savesKept_)
        {
            std::string ignored;
            executeMainCheat(std::string(kMainLib) + "__gcm_gmc_main.keep(false)", ignored);
            savesKept_ = false;
        }
        CDPBase::detach();
    }

    // ============================================================
    // Cheat Functions
    // ============================================================

    bool setMoney(bool enable, int value, std::string &message)
    {
        return hold("score", enable, value, 0, 2000000000, message);
    }

    bool setCoins(bool enable, int value, std::string &message)
    {
        return hold("coins", enable, value, 0, 9999, message);
    }

    bool setDynamite(bool enable, int value, std::string &message)
    {
        return hold("stick", enable, value, 0, 99, message);
    }

    bool setMinerStrength(bool enable, int value, std::string &message)
    {
        return run("set('s', " + std::to_string(enable ? std::clamp(value, 10, 19) : 0) + ")", message);
    }

    bool freezeTime(bool enable, std::string &message)
    {
        return run(std::string("set('dec', ") + (enable ? "0" : "1") + ")", message);
    }

    bool reusableSaves(bool enable, std::string &message)
    {
        if (!prepareMain(message) ||
            !executeMainCheat(std::string(kMainLib) + "__gcm_gmc_main.keep(" + (enable ? "true" : "false") + ")", message))
            return false;
        savesKept_ = enable;
        return true;
    }

private:
    std::string lib_;
    unsigned prepared_ = 0;     // the page instance prepare() last readied
    unsigned mainPrepared_ = 0; // the instance prepareMain() last readied
    bool savesKept_ = false;    // Reusable Saves is on in the main process

    /// Holds a number on _root while the cheat is on.
    bool hold(const char *name, bool enable, int value, int min, int max, std::string &message)
    {
        return run(std::string("hold('") + name + "', " + (enable ? std::to_string(std::clamp(value, min, max)) : "null") + ")", message);
    }

    bool run(const std::string &call, std::string &message)
    {
        if (!prepareMain(message) || !prepare(message))
            return false;
        return executeCheat(lib_ + "__gcm_gmc." + call, message);
    }

    /// Once per instance, before any cheat: the main process's cheat off, as its switch shows - a
    /// trainer that was not closed cleanly may have left it on.
    bool prepareMain(std::string &message)
    {
        const unsigned instance = getGameInstance();
        if (instance == mainPrepared_)
            return true;
        if (!executeMainCheat(std::string(kMainLib) + "__gcm_gmc_main.keep(false)", message))
            return false;
        mainPrepared_ = instance;
        savesKept_ = false;
        return true;
    }

    /// Once per page: Ruffle's WebAssembly instance into the page, then every cheat off, as the
    /// switches show - a trainer that was not closed cleanly may have left values held.
    bool prepare(std::string &message)
    {
        const unsigned instance = getGameInstance();
        if (instance == prepared_)
            return true;
        const int found = collectObjects("WebAssembly.Instance.prototype", "__gcm_gmc_wasm");
        if (found == 0)
            message = "Please wait until the game has loaded.";
        if (found <= 0 || !executeCheat(lib_ + "__gcm_gmc.reset()", message))
            return false;
        prepared_ = instance;
        return true;
    }

    // ============================================================
    // The blocks: the game's bytes, the trainer's, and where the trainer's literals sit in them
    // ============================================================

    struct Block
    {
        const char *game;
        const char *trainer;
        const char *literals; // byte offsets of the 32-bit literals: dec, or s1 and s2
    };

    static constexpr Block kBlocks[] = {
        // timer 570 frame 19
        {"882800060074696d65005f726f6f7400676d54002f3a6275737900656e6400676f746f416e64506c617900960200080096020008001c960500070100"
         "00000b1d96020008011c960200080296020008001c4f960500070000000096020008001c4812129d02004d00960200080096050007000000001d9602"
         "0008031c960500070100000049129d02000b008102000100069902001a009602000804960500070100000096020008011c9602000805521799020027"
         "00960500070a00000096020008001c4812129d02000b00810200130006990200060081020001000600",
         "882800060074696d65005f726f6f7400676d54002f3a6275737900656e6400676f746f416e64506c617900960400080008001c96050007010000000b"
         "1d96020008011c960400080208001c4f9606000074686973001c960700070100000008011c960b000053475241436865636b00521796070007000000"
         "0008001c489d02003b00960700080007000000001d96020008031c9605000701000000499d020015009609000804070100000008011c960200080552"
         "170081020001000600960700070a00000008001c489d02000700810200130006008102000100060000",
         R"({"dec":55})"},
        // timer 772 frame 19
        {"882900060074696d65005f726f6f7400676d54002f3a627573790061656e6400676f746f416e64506c617900960200080096020008001c9605000701"
         "0000000b1d96020008011c960200080296020008001c4f960500070000000096020008001c4812129d02004d00960200080096050007000000001d96"
         "020008031c960500070100000049129d02000b008102000100069902001a009602000804960500070100000096020008011c96020008055217990200"
         "2700960500070a00000096020008001c4812129d02000b00810200130006990200060081020001000600",
         "882900060074696d65005f726f6f7400676d54002f3a627573790061656e6400676f746f416e64506c617900960400080008001c9605000701000000"
         "0b1d96020008011c960400080208001c4f960700070000000008011c960b000053475241436865636b005217960700070000000008001c489d02003b"
         "00960700080007000000001d96020008031c9605000701000000499d020015009609000804070100000008011c960200080552170081020001000600"
         "960700070a00000008001c489d0200070081020013000600810200010006000000000000000000000000",
         R"({"dec":56})"},
        // timer 899 frame 19
        {"882900060074696d65005f726f6f7400676d54002f3a627573790062656e6400676f746f416e64506c617900960200080096020008001c9605000701"
         "0000000b1d96020008011c960200080296020008001c4f960500070000000096020008001c4812129d02004d00960200080096050007000000001d96"
         "020008031c960500070100000049129d02000b008102000100069902001a009602000804960500070100000096020008011c96020008055217990200"
         "2700960500070a00000096020008001c4812129d02000b00810200130006990200060081020001000600",
         "882900060074696d65005f726f6f7400676d54002f3a627573790062656e6400676f746f416e64506c617900960400080008001c9605000701000000"
         "0b1d96020008011c960400080208001c4f9606000074686973001c960700070100000008011c960b000053475241436865636b005217960700070000"
         "000008001c489d02003b00960700080007000000001d96020008031c9605000701000000499d020015009609000804070100000008011c9602000805"
         "52170081020001000600960700070a00000008001c489d02000700810200130006008102000100060000",
         R"({"dec":56})"},
        // timer 986 frame 19
        {"882900060074696d65005f726f6f7400676d54002f3a627573790064656e6400676f746f416e64506c617900960200080096020008001c9605000701"
         "0000000b1d96020008011c960200080296020008001c4f960500070000000096020008001c4812129d02004d00960200080096050007000000001d96"
         "020008031c960500070100000049129d02000b008102000100069902001a009602000804960500070100000096020008011c96020008055217990200"
         "2700960500070a00000096020008001c4812129d02000b00810200130006990200060081020001000600",
         "882900060074696d65005f726f6f7400676d54002f3a627573790064656e6400676f746f416e64506c617900960400080008001c9605000701000000"
         "0b1d96020008011c960400080208001c4f960700070000000008011c960b000053475241436865636b005217960700070000000008001c489d02003b"
         "00960700080007000000001d96020008031c9605000701000000499d020015009609000804070100000008011c960200080552170081020001000600"
         "960700070a00000008001c489d0200070081020013000600810200010006000000000000000000000000",
         R"({"dec":56})"},
        // SGRACheck body
        {"96020008001c96050007010000004912129d02000500960100033e96020008281c960500070100000049129d02008200836c004653436f6d6d616e64"
         "3a666c61736873747564696f2e657865635f616476007469746c652c78506f732c79506f732c77696474682c6865696768742c6170706e616d652c61"
         "70702c7374617274496e466f6c6465722c7072696f726974792c77696e646f7753746174757300960200082896050007000000001d960100033e9602"
         "0008291c960200082d49129d02003c01960200082b1c960500070000000049129d02005100833b004653436f6d6d616e643a666c6173687374756469"
         "6f2e6c6f616466726f6d66696c65005347524146696c656e616d652c5347524152657475726e00960200082b96050007010000001d990200d1009602"
         "00080f1c9605000701000000960200082e3d17960200080096050007000000001d960200082f96020008051c960500070d0000000c96020008031c47"
         "96050007070000000d1d9602000830960200082f1c960500070100000096020008311c9602000832521d96020008331c96020008301c49129d020021"
         "00960200080d96050007010000001d960200080e96050007000000001d9902000e00960200080d96050007000000001d96020008131c960200050149"
         "129d02001400960500070000000096020008143d179902000100049902004000833d004653436f6d6d616e643a666c61736873747564696f2e66696c"
         "65657869737473005347524146696c656e616d652c66696c65457869737473466c616700",
         "961200002f3a73636f726500002f3a73636f7265001c1d961200002f3a636f696e7300002f3a636f696e73001c1d960900002f3a737469636b001c96"
         "0500070100000047960c000701000000005f726f6f74001c9608000064796e4d6f76004e960d0000676f746f416e6453746f70005217960e00007400"
         "00617267756d656e7473001c96050007000000004e3c9603000074001c96010003499d0200c300960a000700000000070000000048129d02005c0096"
         "03000074001c9607000067636d4d73004e9601000349129d020024009603000074001c9618000067636d4d7300002f3a6d696e6572537472656e6774"
         "68001c4f961600002f3a6d696e6572537472656e6774680007000000001d009603000074001c9607000067636d4d73004e96010003499d0200370096"
         "1400002f3a6d696e6572537472656e677468000074001c9607000067636d4d73004e1d9603000074001c9608000067636d4d7300034f000000000000"
         "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "000000000000000000000000000000000000000000000000000000000000000000000000",
         R"({"s1":168,"s2":265})"},
    };

    // ============================================================
    // The page library: globalThis.__gcm_gmc
    // ============================================================

    std::string buildLib() const
    {
        std::string blocks = "[";
        for (const Block &b : kBlocks)
            blocks += std::string(blocks.size() > 1 ? "," : "") + "['" + b.game + "','" + b.trainer + "'," + b.literals + "]";
        blocks += "]";

        std::string lib = kLib;
        lib.replace(lib.find("__BLOCKS__"), 10, blocks);
        lib.replace(lib.find("__REPORT__"), 10, reportFailure("e"));
        return lib;
    }

    static constexpr const char *kLib = R"JS(globalThis.__gcm_gmc ??= (() => {
  const hex = h => Uint8Array.from(h.match(/../g), x => parseInt(x, 16));
  const defs = __BLOCKS__.map(([orig, neu, marks]) => {
    const d = { orig: hex(orig), neu: hex(neu), marks, open: new Uint8Array(orig.length / 2) };
    for (const at of Object.values(marks)) d.open.fill(1, at, at + 4);
    return d;
  });
  const g = { state: { dec: 1, s: 0 }, held: {}, timer: 0, sites: null, root: 0, installed: false };
  const fail = key => { throw new Error(key); };

  g.view = () => {
    const inst = (globalThis.__gcm_gmc_wasm || []).find(i => i && i.exports && i.exports.memory &&
      Object.keys(i.exports).some(k => k.startsWith('rufflehandle_')));
    if (!inst) fail('Please wait until the game has loaded.');
    const buf = inst.exports.memory.buffer;
    return { u8: new Uint8Array(buf), u32: new Uint32Array(buf), dv: new DataView(buf), size: buf.byteLength };
  };

  // Ruffle's AVM1 objects keep their properties in an IndexMap: a Vec header {cap, ptr, len} of
  // 40-byte entries - the value (tag byte at +0, a number's f64 at +8), the key at +32, a string
  // box with its chars at +8 and length at +12.
  const keyName = (v, k) => {
    if (k < 16 || k + 16 > v.size || k % 4) return null;
    const p = v.u32[(k + 8) >> 2], len = v.u32[(k + 12) >> 2];
    if (!(len > 0 && len < 64) || p + len > v.size) return null;
    let s = '';
    for (let i = 0; i < len; i++) { const c = v.u8[p + i]; if (c < 32 || c > 126) return null; s += String.fromCharCode(c); }
    return s;
  };
  const isEntry = (v, e) => v.u8[e] <= 6 && keyName(v, v.u32[(e + 32) >> 2]) !== null;
  const mapOk = (v, h, mustHave) => {
    const w = h >> 2, cap = v.u32[w - 1], ptr = v.u32[w], len = v.u32[w + 1];
    if (len < 1 || len > 4096 || cap < len || cap > 8192 || ptr % 8 || ptr < 1024 || ptr + cap * 40 > v.size) return false;
    let found = false;
    for (let i = 0; i < len; i++) {
      const e = ptr + i * 40;
      if (!isEntry(v, e)) return false;
      if (keyName(v, v.u32[(e + 32) >> 2]) === mustHave) found = true;
    }
    return found;
  };
  // _root: the one map whose entries are all whole and that holds the game's gmUsm function
  const rootMap = v => {
    if (g.root && mapOk(v, g.root, 'gmUsm')) return g.root;
    const found = [];
    for (let w = 1; w < v.u32.length - 1; w++) {
      const cap = v.u32[w - 1], ptr = v.u32[w], len = v.u32[w + 1];
      if (len < 50 || len > 4096 || cap < len || cap > 8192 || ptr % 8 || ptr < 1024 || ptr + cap * 40 > v.size) continue;
      if (!isEntry(v, ptr) || !isEntry(v, ptr + (len - 1) * 40)) continue;
      if (mapOk(v, w * 4, 'gmUsm')) found.push(w * 4);
    }
    g.root = found.length === 1 ? found[0] : 0;
    return g.root;
  };
  // a number on _root; null before the game has started a run
  const number = name => {
    const v = g.view(), r = rootMap(v);
    if (!r) return null;
    const ptr = v.u32[r >> 2], len = v.u32[(r >> 2) + 1];
    for (let i = 0; i < len; i++) {
      const e = ptr + i * 40;
      if (keyName(v, v.u32[(e + 32) >> 2]) === name) return v.u8[e] === 3 ? { v, e } : null;
    }
    return null;
  };
  const write = () => {
    for (const [name, value] of Object.entries(g.held)) {
      const n = number(name);
      if (n && n.v.dv.getFloat64(n.e + 8, true) !== value) n.v.dv.setFloat64(n.e + 8, value, true);
    }
  };

  // The replaced action blocks, wherever Ruffle holds the SWF: each found as the game's own bytes or
  // as the trainer's (its literals aside). Only whole copies are taken.
  const holds = (u8, at, d, own) => {
    const p = own ? d.neu : d.orig;
    if (at + p.length > u8.length) return false;
    for (let j = 0; j < p.length; j++) if (u8[at + j] !== p[j] && !(own && d.open[j])) return false;
    return true;
  };
  const findSites = v => {
    const u8 = v.u8, heads = new Map();
    const key = (a, i) => (a[i] | a[i + 1] << 8 | a[i + 2] << 16 | a[i + 3] << 24) >>> 0;
    for (const d of defs) for (const p of [d.orig, d.neu]) { const k = key(p, 0); if (!heads.has(k)) heads.set(k, new Set()); heads.get(k).add(d); }
    const firsts = new Set(defs.flatMap(d => [d.orig[0], d.neu[0]]));
    const sites = [];
    for (let i = 0, n = u8.length - 4; i < n; i++) {
      if (!firsts.has(u8[i])) continue;
      const hit = heads.get(key(u8, i));
      if (!hit) continue;
      for (const d of hit) if (holds(u8, i, d, false) || holds(u8, i, d, true)) sites.push({ at: i, d });
    }
    if (!defs.every(d => sites.some(s => s.d === d))) fail('This version of the game is not supported.');
    return sites;
  };
  const sitesOk = v => g.sites && g.sites.every(s => holds(v.u8, s.at, s.d, true) || holds(v.u8, s.at, s.d, false));
  const literals = (v, s) => {
    const m = s.d.marks;
    if ('dec' in m) v.dv.setInt32(s.at + m.dec, g.state.dec, true);
    if ('s1' in m) { v.dv.setInt32(s.at + m.s1, g.state.s, true); v.dv.setInt32(s.at + m.s2, g.state.s, true); }
  };

  g.install = () => {
    const v = g.view();
    if (!sitesOk(v)) g.sites = findSites(v);
    for (const s of g.sites) { if (!holds(v.u8, s.at, s.d, true)) v.u8.set(s.d.neu, s.at); literals(v, s); }
    g.installed = true;
    return 'ok';
  };
  g.set = (what, value) => { g.state[what] = value; return g.install(); };
  // Holds a number on _root while value is not null: written now, and every 100 ms after, so a
  // purchase or a pickup cannot move it. The timer blocks re-set it each second in a level, which
  // is what shows it in the HUD.
  g.hold = (name, value) => {
    if (value === null) delete g.held[name]; else g.held[name] = value;
    g.install();
    write();
    if (Object.keys(g.held).length && !g.timer)
      g.timer = setInterval(() => { try { write(); } catch (e) { __REPORT__ } }, 100);
    if (!Object.keys(g.held).length && g.timer) { clearInterval(g.timer); g.timer = 0; }
    return 'ok';
  };
  const stopHolds = () => { g.held = {}; if (g.timer) clearInterval(g.timer); g.timer = 0; };
  // a trainer starting: every cheat off, as its switches show
  g.reset = () => { stopHolds(); g.state = { dec: 1, s: 0 }; return g.installed ? g.install() : 'ok'; };
  // a trainer closing: the game's own code back
  g.restore = () => {
    stopHolds();
    if (!g.installed) return 'ok';
    const v = g.view();
    if (!sitesOk(v)) g.sites = findSites(v);
    for (const s of g.sites) v.u8.set(s.d.orig, s.at);
    g.state = { dec: 1, s: 0 };
    g.installed = false;
    return 'ok';
  };
  return g;
})();
)JS";

    // ============================================================
    // The main process's library: globalThis.__gcm_gmc_main
    // ============================================================

    static constexpr const char *kMainLib = R"JS(globalThis.__gcm_gmc_main ??= (() => {
  const g = { drop: null };
  // The wrapper's save store, as the game loaded it: records-host calls it through these exports.
  const store = () => {
    const cache = process.mainModule.constructor._cache;
    const key = Object.keys(cache).find(k => /[\\/]main[\\/]records-store\.js$/.test(k));
    const rs = key && cache[key].exports;
    if (!rs || typeof rs.save1pDrop !== 'function' || typeof rs.save1pGet !== 'function' || !Array.isArray(rs.SAVE1P_PAID))
      throw new Error('This version of the game is not supported.');
    return rs;
  };
  // In place of save1pDrop(seg, mode): the save stays, unsure, so the game numbers it past its Steam
  // stat at the next Continue instead of refusing it as used.
  const keep = (seg, m) => {
    const save = seg && seg.save1p && seg.save1p.saves && seg.save1p.saves[m];
    if (save) save.sure = false;
  };
  keep.gcm = true;
  g.keep = on => {
    const rs = store();
    if (on && !rs.save1pDrop.gcm) { g.drop = rs.save1pDrop; rs.save1pDrop = keep; }
    if (!on && rs.save1pDrop.gcm && g.drop) { rs.save1pDrop = g.drop; g.drop = null; }
    return 'ok';
  };
  return g;
})();
)JS";
};
