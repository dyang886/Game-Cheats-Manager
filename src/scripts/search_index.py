import hashlib
import json
import os
import re
import string
import threading
import unicodedata
from functools import cached_property

import zhon.hanzi
from pypinyin import Style, lazy_pinyin
from rapidfuzz import fuzz, process
from rapidfuzz.distance import OSA

from config import DATABASE_PATH, is_chinese

try:
    from opencc import OpenCC
    _to_simplified = OpenCC('t2s').convert
except Exception as e:  # e.g. a build without OpenCC's dictionaries
    print(f"OpenCC unavailable, so Traditional Chinese matches by sound only: {e}")

    def _to_simplified(text):
        return text

# --- Tunables -------------------------------------------------------------
MIN_QUERY_LEN = 2          # reject shorter latin queries (1 char matches nothing useful)
MIN_SUBSTR_LEN = 3         # shorter latin queries match only an acronym or a whole word
ANYWHERE_MIN_LEN = 5       # shorter latin queries must start at a word (war: not Hogwarts; craft: Minecraft)
TRANSLATE_THRESHOLD = 85   # cutoff for the fuzzy name -> translation fallback
TYPO_MIN_LEN = 5           # shorter latin queries get no typo allowance
TYPO_LONG_LEN = 9          # from this length a query, or one of its words, may have 2 typos instead of 1
ROMANIZED_MIN_LEN = 4      # min letters for a latin query to be tried as pinyin
FOLDED_MIN_SYLLABLES = 3   # min syllables a romanized query spans to be read with zh/z, ch/c, sh/s, ng/n alike
SOUND_EDIT_MIN = 4         # min Chinese characters for one wrong, missing or extra character
TRAINER_WORDS = re.compile(r'修改器|风灵月影|\btrainers?\b', re.I)  # dropped from the query by the tolerant tier

_PUNCTUATION = (string.punctuation + zhon.hanzi.punctuation).replace('&', '').replace('+', '')
_TOKEN = re.compile(r'(?P<num>\d+)|(?P<word>[A-Za-z]+)|.', re.S)
_LATIN_ACCENT = re.compile(r'(?<=[A-Za-z])[̀-ͯ]+')   # combining marks on a latin letter
_ROMAN = re.compile(r'(?=[ivx])x{0,3}(?:ix|iv|v?i{0,3})', re.I)   # I..XXXIX as a whole word
_HANZI = re.compile(f'[{zhon.hanzi.characters}]')
_HANZI_RUN = re.compile(f'[{zhon.hanzi.characters}0-9]+')
_ROMAN_MAP = [
    (1000, 'M'), (900, 'CM'), (500, 'D'), (400, 'CD'), (100, 'C'), (90, 'XC'),
    (50, 'L'), (40, 'XL'), (10, 'X'), (9, 'IX'), (5, 'V'), (4, 'IV'), (1, 'I'),
]


def _arabic_to_roman(num):
    if num == 0:
        return '0'
    roman = ''
    for value, symbol in _ROMAN_MAP:
        while num >= value:
            roman += symbol
            num -= value
    return roman


# --- Shared transforms ----------------------------------------------------

def _fold(text):
    """Latin letters without their accents (Bō -> Bo, Krzyżacy -> Krzyzacy), as some sources
    write names in ASCII. Other scripts are left as they are (kana keep their dakuten)."""
    if text.isascii():
        return text
    return unicodedata.normalize('NFC', _LATIN_ACCENT.sub('', unicodedata.normalize('NFD', text)))


def _marked(text, amp_as_and=False):
    """sanitize(text), the offsets in it where a number ends (so that 2 never matches inside
    3: ii is in iii, but not where a number ends), and where latin words and numbers start.
    amp_as_and reads & as the word and, for matching (Might & Magic = Might and Magic); the
    translation keys keep it."""
    out, ends, starts, pos = [], set(), set(), 0
    for m in _TOKEN.finditer(text):
        token, kind = m.group(), m.lastgroup
        if kind == 'num':
            piece = _arabic_to_roman(int(token))
        elif kind is None and (token in _PUNCTUATION or token.isspace()):
            continue
        elif token == '&' and amp_as_and:
            piece, kind = 'and', 'word'
        else:
            piece = token
        if kind:
            starts.add(pos)
        out.append(piece)
        pos += len(piece.lower())
        if kind == 'num' or (kind == 'word' and _ROMAN.fullmatch(token)):
            ends.add(pos)
    # Lowercased whole, as a word-final Σ becomes ς only in context (same length either way)
    return ''.join(out).lower(), ends, starts


def sanitize(text):
    """Numbers -> roman, latin accents dropped, punctuation/space dropped, lowercase."""
    return _marked(_fold(text))[0]


def _contains(needle, haystack, ends, number_at_end, starts=None):
    """needle occurs in haystack; a needle ending in a number only where a number of the
    haystack ends too; with starts given, only where a word of the haystack starts."""
    if not number_at_end and starts is None:
        return needle in haystack
    i = haystack.find(needle)
    while i != -1:
        if (starts is None or i in starts) and (not number_at_end or i + len(needle) in ends):
            return True
        i = haystack.find(needle, i + 1)
    return False


def _acronym(text):
    """Word initials with numbers counted whole (Left 4 Dead 2 -> livdii), and where the
    numbers end."""
    out, ends, pos = [], set(), 0
    for word in re.findall(r'[A-Za-z0-9]+', text):
        digits = re.match(r'\d+', word)
        if digits:
            piece, number = _arabic_to_roman(int(digits.group())).lower(), True
        elif _ROMAN.fullmatch(word):
            piece, number = word.lower(), True
        else:
            piece, number = word[0].lower(), False
        out.append(piece)
        pos += len(piece)
        if number:
            ends.add(pos)
    return ''.join(out), ends


def _query_acronym(text):
    """A query read as initials: each letter one, each number counted whole (gta5 -> gtav)."""
    return ''.join(_arabic_to_roman(int(t)).lower() if t.isdigit() else t
                   for t in re.findall(r'\d+|[a-z]', text.lower()))


def _acronym_hit(query, acronym, ends, number_at_end):
    """query equals the title's initials, or (3+ chars) starts them."""
    if len(query) < 2 or len(acronym) < 2:
        return False
    if not (query == acronym or (len(query) >= 3 and acronym.startswith(query))):
        return False
    return not number_at_end or len(query) in ends


def _latin_words(text):
    """(sanitized word, is a number) per latin word or number."""
    return [(sanitize(w), w.isdigit() or bool(_ROMAN.fullmatch(w)))
            for w in re.findall(r'[A-Za-z]+|\d+', text)]


def _syllables(text):
    """Pinyin per character, no tones; a run of letters or digits stays one token."""
    out = []
    for token in lazy_pinyin(text, style=Style.NORMAL):
        token = re.sub(r'[^a-z0-9]', '', token.lower())
        if token:
            out.append(token)
    return out


def _near_run(query, title, edits):
    """Some run of the title's tokens is within `edits` edits of the query's tokens."""
    n = len(query)
    if n == 0 or len(title) < n - edits:
        return False
    if edits == 0:
        return any(title[i:i + n] == query for i in range(len(title) - n + 1))
    if len(set(query) & set(title)) < n - edits:
        return False
    for size in range(max(1, n - edits), n + edits + 1):
        for i in range(len(title) - size + 1):
            if OSA.distance(query, title[i:i + size], score_cutoff=edits) <= edits:
                return True
    return False


def _subsequence(query, tokens):
    it = iter(tokens)
    return all(token in it for token in query)


def _spellings(syllable):
    """Ways a syllable may be typed with zh/z, ch/c, sh/s and ng/n alike (sheng: sen, shen, seng, sheng)."""
    base = re.sub(r'ng$', 'n', re.sub(r'^([zcs])h', r'\1', syllable))
    heads = {base, base[0] + 'h' + base[1:]} if base[:1] in ('z', 'c', 's') else {base}
    return heads | {h + 'g' for h in heads if h.endswith('n')}


def _folded(letters, syllables, min_count):
    """letters spell min_count+ whole syllables in a row, with zh/z, ch/c, sh/s, ng/n alike."""
    spellings = [_spellings(s) for s in syllables]
    for start in range(len(syllables)):
        reached = {0}
        for k in range(start, len(syllables)):
            reached = {p + len(sp) for p in reached for sp in spellings[k] if letters.startswith(sp, p)}
            if not reached:
                break
            if len(letters) in reached and k - start + 1 >= min_count:
                return True
    return False


def _aligned(letters, syllables):
    """letters spell 2+ whole syllables in a row (heishenhua ~ hei shen hua)."""
    bounds, pos = {0: 0}, 0
    for count, syllable in enumerate(syllables, 1):
        pos += len(syllable)
        bounds[pos] = count
    joined = ''.join(syllables)
    i = joined.find(letters)
    while i != -1:
        end = i + len(letters)
        if i in bounds and end in bounds and bounds[end] - bounds[i] >= 2:
            return True
        i = joined.find(letters, i + 1)
    return False


# --- Matching -------------------------------------------------------------

class Names:
    """A trainer's names prepared for matching: English as listed, Chinese from
    translations.json (Traditional characters made Simplified). Only the tolerant tier
    needs the pinyin and the typo words, so they are worked out on first use."""

    def __init__(self, en, zh):
        self.en = _fold(en or '')
        self.en_s, self.en_ends, self.en_starts = _marked(self.en, amp_as_and=True)
        self.en_acronym, self.en_acronym_ends = _acronym(self.en)
        self.en_words = set(re.findall(r'[a-z0-9]+', self.en.lower()))
        self.zh = _to_simplified(_fold(zh)) if zh else ''
        self.zh_s, self.zh_ends, _ = _marked(self.zh, amp_as_and=True)
        self.zh_hanzi = bool(_HANZI.search(self.zh))   # some 'Chinese' names are latin only: ORE, F1 24

    @cached_property
    def en_typo_words(self):
        """Words, then adjacent words joined (elden ring -> eldenring) for a lost space."""
        words = _latin_words(self.en)
        joined = [(a + b, False) for (a, a_num), (b, b_num) in zip(words, words[1:])
                  if not a_num and not b_num and len(a) >= 3 and len(b) >= 3]
        return words + joined

    @cached_property
    def zh_syllables(self):
        return _syllables(self.zh) if self.zh else []


class _ChinesePart:
    """A run of Chinese characters (digits kept) from a query."""

    def __init__(self, text):
        self.s, self.ends, _ = _marked(text, amp_as_and=True)
        self.number_at_end = len(self.s) in self.ends
        self.syllables = _syllables(text)
        self.numbers = [s for s in self.syllables if s.isdigit()]
        self.core = [s for s in self.syllables if not s.isdigit()]


class QueryMatcher:
    """A query's match forms, worked out once and tested against many trainers.

    exact():    a Chinese query is inside the Chinese name; an English one is inside the
                English name (starting at a word when under 5 characters), is its acronym,
                or (2 letters) one of its words. Numbers match only the same number.
    tolerant(): for when exact() matched nothing at all. Chinese: same sound (homophone
                typos), one extra character in the title for 3 characters, one wrong or
                missing character from 4, or the title inside the query. English: a typo or
                two per word, or romanized pinyin of the Chinese name. Trainer words
                (修改器, trainer) are dropped first."""

    def __init__(self, raw_keyword):
        text = _to_simplified(_fold(raw_keyword.strip()))
        self.chinese = bool(_HANZI.search(text))
        self.latin = bool(re.search(r'[A-Za-z]', text))
        self.s, ends, _ = _marked(text, amp_as_and=True)
        self.number_at_end = len(self.s) in ends

        # English
        alnum = re.sub(r'[^a-z0-9]', '', text.lower())
        self.acronym = _query_acronym(text)
        self.short_word = alnum if 2 <= len(alnum) < MIN_SUBSTR_LEN else ''
        self.anywhere = len(alnum) >= ANYWHERE_MIN_LEN   # as typed: ds3 is short, though dsiii is not
        self.words = _latin_words(text)
        self.letters = re.sub(r'[^a-z]', '', text.lower())

        # Chinese: a pure Chinese query is one part; a mixed one is split by script
        if self.chinese and not self.latin:
            self.parts = [_ChinesePart(text)]
        else:
            self.parts = [_ChinesePart(run) for run in _HANZI_RUN.findall(text) if _HANZI.search(run)]
        self.latin_parts = [p.lower() for p in re.findall(r'[A-Za-z]+', text)]

        stripped = TRAINER_WORDS.sub(' ', text).strip()
        self._core = QueryMatcher(stripped) if stripped != text and sanitize(stripped) else self

    # --- tiers
    def exact(self, names):
        if not self.chinese:
            return self._english_exact(names)
        if not self.latin:
            return self._chinese_exact(self.parts[0], names)
        # Chinese names often carry latin (GTA在线模式), else each script in its own name
        if names.zh_s and _contains(self.s, names.zh_s, names.zh_ends, self.number_at_end):
            return True
        return all(self._chinese_exact(p, names) for p in self.parts) and self._latin_parts_in(names)

    def tolerant(self, names):
        core = self._core
        if core is not self and core.exact(names):
            return True
        return core._tolerant(names)

    def _tolerant(self, names):
        if not self.chinese:
            return self._typo_hit(names) or self._romanized_hit(names)
        if not self.latin:
            return self._chinese_tolerant(self.parts[0], names)
        return all(self._chinese_tolerant(p, names) for p in self.parts) and self._latin_parts_in(names)

    # --- English
    def _english_exact(self, names):
        if len(self.s) >= MIN_SUBSTR_LEN:
            starts = None if self.anywhere else names.en_starts
            if _contains(self.s, names.en_s, names.en_ends, self.number_at_end, starts):
                return True
        if _acronym_hit(self.acronym, names.en_acronym, names.en_acronym_ends, self.number_at_end):
            return True
        return bool(self.short_word) and self.short_word in names.en_words

    def _typo_hit(self, names):
        """Each query word is a title word with a typo or two, numbers exact, within a
        budget for the whole query."""
        budget = 2 if len(self.s) >= TYPO_LONG_LEN else 1 if len(self.s) >= TYPO_MIN_LEN else 0
        title = names.en_typo_words
        if not budget or not self.words or not title:
            return False
        plain = [w for w, number in title if not number]
        spent = 0
        for word, number in self.words:
            if number or len(word) <= 2:
                if all(word != w for w, _ in title):
                    return False
                continue
            cap = 2 if len(word) >= TYPO_LONG_LEN else 1
            best = min((OSA.distance(word, w, score_cutoff=cap) for w in plain), default=cap + 1)
            spent += best
            if best > cap or spent > budget:
                return False
        return True

    def _romanized_hit(self, names):
        """The letters are pinyin: whole syllables of the Chinese name, or all of it."""
        if len(self.letters) < ROMANIZED_MIN_LEN or not names.zh_syllables:
            return False
        syllables = names.zh_syllables
        if _aligned(self.letters, syllables) or (len(syllables) >= 3 and ''.join(syllables) in self.letters):
            return True
        # Typed with an accent (aierdenfahuan for ai er deng fa huan): only over 3+ syllables
        return _folded(self.letters, syllables, FOLDED_MIN_SYLLABLES)

    # --- Chinese
    @staticmethod
    def _chinese_exact(part, names):
        return bool(names.zh_s) and _contains(part.s, names.zh_s, names.zh_ends, part.number_at_end)

    @staticmethod
    def _chinese_tolerant(part, names):
        if not names.zh_hanzi:
            return False
        # The whole title inside the query: 艾尔登法环中文版
        if len(names.zh_s) >= 2 and _contains(names.zh_s, part.s, part.ends, len(names.zh_s) in names.zh_ends):
            return True
        title = names.zh_syllables
        if any(n not in title for n in part.numbers):
            return False
        core, title_core = part.core, [s for s in title if not s.isdigit()]
        n = len(core)
        if n >= 2:
            if _near_run(core, title_core, 0):                      # same sound: 黑神化, 隻狼
                return True
            if n == 3 and any(_subsequence(core, title_core[i:i + 4]) for i in range(len(title_core) - 3)):
                return True                                         # one extra character: 忍这龟
            if n >= SOUND_EDIT_MIN and _near_run(core, title_core, 1):
                return True                                         # one wrong or missing: 霍格沃兹
        # The title's sound inside the query: 埃尔登发还黑暗君主
        return len(title) >= 3 and _near_run(title, part.syllables, 0)

    def _latin_parts_in(self, names):
        return all(p in names.en_s or p in names.en_acronym or p in names.zh_s for p in self.latin_parts)


# --- translations.json ----------------------------------------------------

class TranslationIndex:
    """In-memory, hash-cached view of translations.json for fast bilingual lookup."""

    def __init__(self):
        self._lock = threading.Lock()
        self._hash = None
        self._built = False
        self.en_to_zh = {}        # sanitized en -> zh
        self.zh_to_en = {}        # sanitized zh -> en
        self.en_keys = []         # sanitized en, for fuzzy fallback
        self.zh_keys = []
        self._names = {}          # (name, given zh) -> Names, for this build

    def _path(self):
        return os.path.join(DATABASE_PATH, "translations.json")

    def _read(self):
        try:
            with open(self._path(), 'rb') as f:
                return f.read()
        except OSError:
            return None

    def refresh(self):
        """Rebuild if translations.json content changed. Call once per search; it reads the
        file, so per-result lookups rely on _ensure_built() instead."""
        raw = self._read()
        digest = hashlib.md5(raw).hexdigest() if raw is not None else None
        if self._built and digest == self._hash:
            return
        with self._lock:
            if not (self._built and digest == self._hash):
                self._build(raw, digest)

    def _ensure_built(self):
        if not self._built:
            self.refresh()

    def _build(self, raw, digest):
        try:
            data = json.loads(raw) if raw else []
        except ValueError:
            data = []
        en_to_zh, zh_to_en = {}, {}
        for trainer in data:
            en, zh = trainer.get('en_US'), trainer.get('zh_CN')
            if not en or not zh:
                continue
            en_to_zh.setdefault(sanitize(en), zh)
            zh_to_en.setdefault(sanitize(zh), en)

        # Swapped in whole, so another thread never sees a half-built index
        self.en_to_zh, self.zh_to_en = en_to_zh, zh_to_en
        self.en_keys, self.zh_keys = list(en_to_zh), list(zh_to_en)
        self._names = {}
        self._hash, self._built = digest, True

    def has_data(self):
        self._ensure_built()
        return bool(self.en_to_zh)

    def translate(self, name, target_language, threshold=TRANSLATE_THRESHOLD):
        """Translate name into target_language ('en'/'zh'): exact dict, then fuzzy fallback."""
        self._ensure_built()
        key = sanitize(name)
        # Read together, so both come from the same build
        with self._lock:
            if target_language == 'zh':
                mapping, keys = self.en_to_zh, self.en_keys
            else:
                mapping, keys = self.zh_to_en, self.zh_keys
        if key in mapping:
            return mapping[key]
        if not keys:
            return None
        match = process.extractOne(key, keys, scorer=fuzz.WRatio, score_cutoff=threshold)
        return mapping[match[0]] if match else None

    def names(self, name, zh=None):
        """Names to match a trainer listed as `name` by. The other language's name is the
        translation the result list shows; pass zh to give it instead (custom-named entries)."""
        self._ensure_built()
        cache = self._names
        key = (name, zh)
        found = cache.get(key)
        if found is None:
            if zh is not None:
                found = Names(name, zh)
            elif is_chinese(name):
                found = Names(self.translate(name, 'en') or '', name)
            else:
                found = Names(name, self.translate(name, 'zh') or '')
            cache[key] = found
        return found


translation_index = TranslationIndex()
