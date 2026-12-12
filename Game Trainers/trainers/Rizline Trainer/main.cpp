#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "God Mode",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.godMode(enable, message); }
    );

    {
        static SubInput bad, miss;
        static SubToggle overwrite;

        ui.apply(
            "Set Result",
            [](Trainer &t, const Value &, std::string &message)
            { return t.setResult(bad.i(), miss.i(), overwrite.on(), message); }
        );

        bad = ui.subInput("Bad", IntInput("0", "0", "9999"));
        miss = ui.subInput("Miss", IntInput("0", "0", "9999"));
        overwrite = ui.subToggle("Overwrite Best Score");
    }
}
