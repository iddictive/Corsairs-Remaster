#!/usr/bin/env python3
"""Check the visual-particle cap and saved graphics options without running the game."""

import importlib.util
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
INCLUDE = ROOT / "experiments/native-metal/engine/src/libs/shared_headers/include"

CPP = r'''
#include "shared/visual_effect_budget.hpp"
#include <cassert>
#include <limits>
#include <vector>

int main(int argc, char** argv)
{
    using storm_metal::visualEffectBudget;
    assert(argc == 2);
    const auto budget = storm_metal::activeVisualEffectBudget();
    const auto parsed = visualEffectBudget(argv[1]);
    assert(budget.maximumActive == parsed.maximumActive);
    const auto unlimited = visualEffectBudget("3");
    assert(unlimited.canAdmit(std::numeric_limits<std::size_t>::max()));
    assert(!unlimited.checkDistant(std::numeric_limits<std::size_t>::max()));
    assert(visualEffectBudget(nullptr).maximumActive == 8192);
    assert(visualEffectBudget("30").maximumActive == 8192);
    assert(visualEffectBudget("").maximumActive == 8192);
    assert(visualEffectBudget("x").maximumActive == 8192);
    if (budget.maximumActive == 0) return 0;
    std::vector<std::size_t> active;
    for (std::size_t i = 0; i < budget.maximumActive; ++i) {
        assert(budget.canAdmit(active.size()));
        active.push_back(i);
    }
    const auto before = active;
    for (int injected = 0; injected < 100; ++injected)
        if (budget.canAdmit(active.size())) active.push_back(42);
    assert(active == before);
    assert(budget.checkDistant(active.size()));
    active.pop_back();
    assert(budget.canAdmit(active.size()));
}
'''

def load_settings():
    spec = importlib.util.spec_from_file_location("metal_graphics_settings", ROOT / "tools/metal_graphics_settings.py")
    settings = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(settings)
    return settings


def main():
    settings = load_settings()
    with tempfile.TemporaryDirectory(prefix="corsairs-particle-budget-") as scratch:
        tmp = Path(scratch)
        cpp = tmp / "budget.cpp"
        cpp.write_text(CPP)
        exe = tmp / "budget"
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra",
                        "-Werror", "-I", str(INCLUDE), str(cpp), "-o", str(exe)], check=True)
        record = tmp / settings.METAL_OPTIONS
        if settings.launch_environment(tmp, {})["STORM_METAL_PARTICLE_BUDGET"] != "1":
            raise AssertionError("legacy/default graphics options must use the Standard mode")
        for value in ("0", "1", "2", "3"):
            record.write_text(f"particle_budget={value}\n")
            env = settings.launch_environment(tmp, {})
            assert env["STORM_METAL_PARTICLE_BUDGET"] == value
            subprocess.run([str(exe), value], env={**os.environ, **env}, check=True)
        record.write_text("particle_budget=4\n")
        try:
            settings.launch_environment(tmp, {})
        except ValueError as invalid:
            assert "particle_budget" in str(invalid)
        else:
            raise AssertionError("out-of-domain settings must not become unlimited")
    print("PASS: four persisted modes, default, invalid input, and full-pool admission")

if __name__ == "__main__":
    main()

