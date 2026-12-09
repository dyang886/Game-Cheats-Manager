#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    {
        static SubToggle explode;

        ui.apply(
            "Complete Level with 3 Stars",
            [](Trainer &t, const Value &, std::string &message)
            { return t.completeLevel(explode.on(), message); }
        );

        explode = ui.subToggle("Explode Pigs", true);
    }

    ui.apply(
        "Add Bird", IntInput("1", "1", "9"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.addBird(value.i(), message); },
        InfoTable("Bird List", {"ID", "Bird"}, {60, 200}, &Trainer::birdList)
    );

    ui.apply(
        "Set Highscore", IntInput("100000", "0", "9999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setHighscore(value.i(), message); },
        "Set Highscore Info"
    );

    ui.toggle(
        "Power-ups & Space Eagle", IntInput("999", "0", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.togglePowerUps(enable, value.i(), message); },
        "Power-ups & Space Eagle Info"
    );
}
