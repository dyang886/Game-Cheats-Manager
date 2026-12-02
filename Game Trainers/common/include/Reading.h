// Reading.h
// What a watch shows (see TrainerApp.h). A trainer.h decides the reading, so these live apart from
// TrainerApp.h, which includes trainer.h before it defines anything of its own.
#pragma once

#include <string>
#include <vector>

/// How a watch colours its reading.
enum class Tone
{
    Neutral,
    Good,
    Bad,
};

/// What a watch shows. text is a translations.json key; anything else is shown as it is.
struct Reading
{
    std::string text;
    Tone tone = Tone::Neutral;
};

/// A watch's readings, one per box, in the order the boxes were named.
using Readings = std::vector<Reading>;
