import concurrent.futures
import time
import traceback

from config import *
from search_index import MIN_QUERY_LEN, QueryMatcher, sanitize, translation_index
from threads.download_base_thread import DownloadBaseThread

# Searched in this order: setting, database file, origin (None: the entry's own), fields copied from the entry
SOURCES = (
    ("enableFling", "fling_archive.json", "fling_archive", ()),
    ("enableFling", "fling_main.json", "fling_main", ("version",)),
    ("enableXiaoXing", "xiaoxing.json", "xiaoxing", ("version",)),
    ("enableCT", "cheat_table.json", "the_cheat_script", ("version", "author", "custom_name", "custom_name_en", "custom_name_zh")),
    ("enableGCM", "gcm_trainers.json", None, ("version", "author", "custom_name", "custom_name_en", "custom_name_zh", "extension")),
)
FLING_ORIGINS = ("fling_archive", "fling_main")


class DownloadDisplayThread(DownloadBaseThread):
    def __init__(self, keyword, parent=None):
        super().__init__(parent)
        self.keyword = keyword
        self.status_pause_time = 0.2

    def run(self):
        try:
            DownloadBaseThread.trainer_urls = []

            # Reject 1-char latin queries; 2-char still works via acronym/whole-word matching
            if not is_chinese(self.keyword) and len(sanitize(self.keyword)) < MIN_QUERY_LEN:
                self.message.emit(tr("Search keyword is too short, please enter at least 2 characters."), "failure")
                self.finished.emit(1)
                return

            # Pick up any updated translation data once, at the start of the search: Chinese names come from it
            translation_index.refresh()
            if not translation_index.has_data():
                self.message.emit(tr("Failed to translate, please update translation data."), "failure")
                self.finished.emit(1)
                return
            self.message.emit(tr("Searching..."), None)

            matcher = QueryMatcher(self.keyword)
            found, searched = [], []
            for setting, file_name, origin, fields in SOURCES:
                if not settings[setting]:
                    continue
                data = self.load_json_content(file_name)
                if not data:
                    self.message.emit(tr("Search failed, please update trainer search data."), "failure")
                    self.finished.emit(1)
                    return

                try:
                    for trainer in data:
                        names = self.trainer_names(trainer)
                        if names is None:
                            continue
                        searched.append((trainer, origin, fields, names))
                        if matcher.exact(names):
                            found.append(self.trainer_entry(trainer, origin, fields))
                except Exception as e:
                    print(f"Error processing {file_name}: {e}")
                    self.message.emit(tr("Search failed, please update trainer search data."), "failure")
                    self.finished.emit(1)
                    return

                self.message.emit(self.source_done_message(file_name), "success")
                time.sleep(self.status_pause_time)

            # Typos, homophones and the like only when nothing matched exactly
            if not found:
                found = [self.trainer_entry(trainer, origin, fields)
                         for trainer, origin, fields, names in searched if matcher.tolerant(names)]

            DownloadBaseThread.trainer_urls = self.prefer_fling_main(found)

            # ======================================================
            # Finalize
            self.message.emit(tr("Translating search results..."), None)
            with concurrent.futures.ThreadPoolExecutor(max_workers=5) as executor:
                futures = {
                    executor.submit(self.translate_trainer, trainer): trainer
                    for trainer in DownloadBaseThread.trainer_urls
                }

            # Update the translated names
            for future in concurrent.futures.as_completed(futures):
                trainer = futures[future]
                if not future.result():
                    self.message.emit(tr("Failed to translate, please update translation data."), "failure")
                    self.finished.emit(1)
                    return
                trainer["trainer_name"] = future.result()

            if not DownloadBaseThread.trainer_urls:
                self.message.emit(tr("No search results found."), "failure")
                self.finished.emit(1)
                return

            # Sort based on translated names
            DownloadBaseThread.trainer_urls.sort(
                key=trainer_sort_key(
                    lambda trainer: trainer["trainer_name"],
                    ignore_prefix=not settings["sortByOrigin"]
                )
            )

            self.message.emit("", "clear")
            for count, trainer in enumerate(DownloadBaseThread.trainer_urls, start=1):
                self.message.emit(f"{count}. {trainer['trainer_name']}", "result")
                print(f"{count}. {trainer['game_name']} | {trainer['trainer_name']} | {trainer['url']}")

            self.finished.emit(0)

        except Exception as e:
            traceback.print_exc()
            self.message.emit(tr("An error occurred while searching for trainers: ") + str(e), "failure")
            self.finished.emit(1)

    @staticmethod
    def trainer_names(trainer):
        """The names a trainer is found by; None for an entry without a game name."""
        game_name = trainer.get("game_name")
        if not game_name:
            return None
        if game_name.lower() != "none":
            return translation_index.names(game_name)
        # Custom-named entries (tools such as Cheat Engine) carry their own names in both languages
        custom = trainer.get("custom_name") or ""
        custom_is_chinese = is_chinese(custom)
        en = trainer.get("custom_name_en") or ("" if custom_is_chinese else custom)
        zh = trainer.get("custom_name_zh") or (custom if custom_is_chinese else "")
        return translation_index.names(en, zh)

    @staticmethod
    def trainer_entry(trainer, origin, fields):
        entry = {
            "game_name": trainer.get("game_name"),
            "trainer_name": None,
            "origin": origin or trainer.get("origin"),  # GCM entries: "gcm", "other" or "ct_other"
            "author": "",
            "custom_name": "",
            "custom_name_en": "",
            "custom_name_zh": "",
            "url": trainer.get("gcm_url"),
            "version": "",
            "extension": ""
        }
        for field in fields:
            entry[field] = trainer.get(field, "")
        return entry

    @staticmethod
    def prefer_fling_main(trainers):
        """One FLiNG trainer per game: the main catalog's over the archive's."""
        fling, others = {}, []
        for trainer in trainers:
            if trainer["origin"] not in FLING_ORIGINS:
                others.append(trainer)
                continue
            norm_name = sanitize(trainer["game_name"])
            current = fling.get(norm_name)
            if current is None or (trainer["origin"] == "fling_main" and current["origin"] == "fling_archive"):
                fling[norm_name] = trainer
        return list(fling.values()) + others

    @staticmethod
    def source_done_message(file_name):
        return {
            "fling_archive.json": tr("Search from FLiNG success!") + " 1/2",
            "fling_main.json": tr("Search from FLiNG success!") + " 2/2",
            "xiaoxing.json": tr("Search from XiaoXing success!"),
            "cheat_table.json": tr("Search from CT success!"),
            "gcm_trainers.json": tr("Search from GCM success!"),
        }[file_name]
