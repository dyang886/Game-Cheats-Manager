#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Auto-Solve Puzzles",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.autoSolvePuzzles(enable, message); },
        "Auto-Solve Puzzles Info"
    );
}
