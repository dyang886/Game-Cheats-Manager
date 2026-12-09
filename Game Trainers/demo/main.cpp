// The UI demo's option list: one of every call TrainerApp.h offers, and the states worth seeing -
// a refusal, a failure after the answer, readings that change. See CMakeLists.txt for what the
// demo is and how to open it, and trainer.h for the answers behind each option.
#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    // A switch, with hover text behind an info mark.
    ui.toggle(
        "God Mode",
        [](Trainer &t, bool, const Value &, std::string &message) { return t.succeed(message); },
        "God Mode Info"
    );

    // A switch the game refuses: the alert, and the switch stays off.
    ui.toggle("Refused Toggle", [](Trainer &t, bool, const Value &, std::string &message) { return t.refuse(message); });

    // A switch that succeeds, then fails 1.5 seconds later: the alert, and the switch goes off.
    ui.toggle("Late Failure", [](Trainer &t, bool enable, const Value &, std::string &message)
              { return t.lateFailure(enable, message); });

    // Checkboxes under a switch: settings its handler reads, locked while it is on.
    {
        static SubToggle coins, gems;
        ui.toggle("Auto Pickup", [](Trainer &t, bool, const Value &, std::string &message) { return t.succeed(message); });
        coins = ui.subToggle("Coins", true);
        gems = ui.subToggle("Gems");
    }

    // Switches with an input, which locks while the switch is on; and two that cannot be on together.
    ui.toggle("Set Exp", IntInput("100", "0", "9999"),
              [](Trainer &t, bool, const Value &, std::string &message) { return t.succeed(message); });
    ui.toggle("Set Stat Points", IntInput("5", "0", "99"),
              [](Trainer &t, bool, const Value &, std::string &message) { return t.succeed(message); });
    ui.exclusive({"Set Exp", "Set Stat Points"});

    ui.separator();

    // Watches: one reading after the label, or a row each under it, read again every half second.
    ui.watch("Player Status", [](Trainer &t, Readings &readings, std::string &message) { return t.watch(readings, message); });
    ui.watch("Enemy Scan", {"Nearest Enemy", "Scans", "Boss"},
             [](Trainer &t, Readings &readings, std::string &message) { return t.watch(readings, message); });

    ui.column(2);

    // An Apply button on its own.
    ui.apply("Unlock All Levels", [](Trainer &t, const Value &, std::string &message) { return t.succeed(message); });

    // An Apply button with an input and a lookup table, and rows of its own: a second input with its
    // own table, a second action that the game refuses, and a checkbox.
    {
        static SubInput level;
        static SubToggle every_item;
        ui.apply("Add Item", IntInput("100", "100", "139"),
                 [](Trainer &t, const Value &, std::string &message) { return t.succeed(message); },
                 InfoTable("Item List", {"ID", "Name", "Type"}, {60, 160, 90}, &Trainer::itemList));
        level = ui.subInput("Item Level", IntInput("1", "1", "8"),
                            InfoTable("Level List", {"Level"}, {120}, &Trainer::levelList));
        ui.subApply("Remove Item", [](Trainer &t, const Value &, std::string &message) { return t.refuse(message); });
        every_item = ui.subToggle("Apply to All Items", true);
    }

    // A decimal input, and hover text.
    ui.apply("Game Speed", FloatInput("1", "0.01", "100"),
             [](Trainer &t, const Value &, std::string &message) { return t.succeed(message); }, "Game Speed Info");
}
