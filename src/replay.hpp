// Records a battle as compact JSON for the HTML viewer.
#pragma once
#include "arena.hpp"

#include <string>
#include <vector>

namespace gb {

class Replay {
public:
    Replay(const Arena& a, const std::vector<std::string>& names, uint64_t seed);
    void capture(const Arena& a); // call after every tick
    std::string json(const Arena& finalState) const;

private:
    std::string header_;
    std::vector<std::string> frames_;
    static std::string frame(const Arena& a, bool initial);
};

} // namespace gb
