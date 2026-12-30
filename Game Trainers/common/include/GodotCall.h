// GodotCall.h
// What a Godot trainer passes to its bridge, defined once for both sides: GodotBase.h writes it on
// the trainer's, GodotBridge.cpp reads it in the game.
//
// The arguments follow the call's PayloadChannel::Call in the same block, each as its type, its size
// and its bytes. Nothing in them points anywhere, so the block reads the same at any address.
#pragma once

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace GodotCall
{
/// The answer to a call that finds no script in the game: it could not be loaded, or the game has
/// removed its node. GodotBase loads it again and repeats the call.
inline constexpr const char *kNotLoaded = "The cheats are not in the game.";

/// An argument, and the GDScript type it arrives as: bool, int, float, String.
using Value = std::variant<bool, int, double, std::string>;

struct Field
{
    uint32_t type; // the Value's index
    uint32_t size;
};

inline std::string Write(const std::vector<Value> &values)
{
    std::string block;
    const auto append = [&block](const void *data, size_t size) { block.append(static_cast<const char *>(data), size); };

    const uint32_t count = static_cast<uint32_t>(values.size());
    append(&count, sizeof(count));
    for (const Value &value : values)
    {
        std::visit(
            [&](const auto &content)
            {
                const void *data = &content;
                size_t size = sizeof(content);
                if constexpr (std::is_same_v<std::decay_t<decltype(content)>, std::string>)
                {
                    data = content.data();
                    size = content.size();
                }
                const Field field{static_cast<uint32_t>(value.index()), static_cast<uint32_t>(size)};
                append(&field, sizeof(field));
                append(data, size);
            },
            value);
    }
    return block;
}

inline std::vector<Value> Read(const void *block)
{
    const char *next = static_cast<const char *>(block);
    const auto take = [&next](void *to, size_t size)
    {
        std::memcpy(to, next, size);
        next += size;
    };

    uint32_t count = 0;
    take(&count, sizeof(count));
    std::vector<Value> values;
    for (uint32_t i = 0; i < count; ++i)
    {
        Field field{};
        take(&field, sizeof(field));
        const auto read = [&](auto content)
        {
            take(&content, sizeof(content));
            values.emplace_back(content);
        };
        switch (field.type) // in the order Value lists them
        {
        case 0:
            read(bool{});
            break;
        case 1:
            read(int{});
            break;
        case 2:
            read(double{});
            break;
        case 3:
            values.emplace_back(std::string(next, field.size));
            next += field.size;
            break;
        default:
            throw std::runtime_error("The call has an argument of an unknown type.");
        }
    }
    return values;
}
} // namespace GodotCall
