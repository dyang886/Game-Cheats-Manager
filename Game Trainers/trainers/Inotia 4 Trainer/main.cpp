#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Freeze Health",
        [](Trainer &t, bool enable, const Value &, std::string &)
        { return enable ? t.freezeHealth() : t.disable("FreezeHealth"); }
    );

    ui.toggle(
        "Freeze Mana",
        [](Trainer &t, bool enable, const Value &, std::string &)
        { return enable ? t.freezeMana() : t.disable("FreezeMana"); }
    );

    ui.apply(
        "Set Coins", IntInput("9999999", "1", "999999999"),
        [](Trainer &t, const Value &value, std::string &)
        { return t.setCoins(value.i()); }
    );

    ui.toggle(
        "Set Exp", IntInput("500000", "1", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setExp(value.i()) : t.disable("SetExp"); }
    );

    ui.toggle(
        "Set Stat Points", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setStatPoints(value.i()) : t.disable("SetStatPoints"); }
    );

    ui.toggle(
        "Set Skill Points", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setSkillPoints(value.i()) : t.disable("SetSkillPoints"); }
    );

    ui.exclusive({"Set Exp", "Set Stat Points", "Set Skill Points"});

    ui.apply(
        "Set Backpack Slot 1",
        [](Trainer &t, const Value &, std::string &message)
        {
            if (t.getSlot1Item() == 0)
            {
                message = "Must have slot 1 item";
                return false;
            }
            unsigned int itemAddr = t.getCurMouseItem();
            if (itemAddr == 0)
            {
                message = "Please select an item with the mouse first.";
                return false;
            }
            return t.setSlot1Item(itemAddr);
        },
        "Save and Reload"
    );

    ui.apply(
        "Unlock All Mercenary Slots",
        [](Trainer &t, const Value &, std::string &)
        { return t.unlockAllMercenarySlots(); }
    );
}
