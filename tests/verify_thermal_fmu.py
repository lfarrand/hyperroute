#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the source FMUs offline on Linux. Supply a Catch2 test executable."""

import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

from fmpy import platform_tuple, read_model_description
from fmpy.fmi2 import FMU2Slave
from fmpy.fmi3 import FMU3Slave


def check(directory, model, version):
    archive = directory / f"{model}{version}.fmu"
    description = read_model_description(
        str(archive), validate=True, validate_variable_names=True, validate_model_structure=True
    )
    assert description.fmiVersion == f"{version}.0"
    assert description.buildConfigurations[0].sourceFileSets[0].sourceFiles == ["thermal.c"]
    root = directory / archive.stem
    with zipfile.ZipFile(archive) as files:
        source = files.extract("sources/thermal.c", root)
    library = root / "binaries" / platform_tuple / "thermal.so"
    library.parent.mkdir(parents=True)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra", "-Werror",
                    "-pedantic", "-O3", "-ffp-contract=off", "-shared", "-fPIC",
                    source, "-lm", "-o", library], check=True)
    cls = FMU2Slave if version == 2 else FMU3Slave
    fmu = cls(guid=description.guid, modelIdentifier=description.coSimulation.modelIdentifier,
              unzipDirectory=str(root), libraryPath=str(library))
    fmu.instantiate()
    try:
        if version == 2:
            fmu.setupExperiment()
        fmu.enterInitializationMode()
        (fmu.setReal if version == 2 else fmu.setFloat64)([1], [1.5])
        (fmu.setInteger if version == 2 else fmu.setInt32)([3], [2])
        fmu.exitInitializationMode()
        read = fmu.getReal if version == 2 else fmu.getFloat64
        assert read([4]) == [23.]
        dt = float(description.defaultExperiment.stepSize)
        if model == "board":
            # The reference includes all copper and dielectric nodes.
            expected = [float(v) for v in (directory / "board.txt").read_text().splitlines()]
            tolerance = 1e-9
        else:
            # C = 2 J/K, G = 0.5 W/K. Switch off the 4.5 W load at 4 s.
            peak = 9 * (1 - math.exp(-1))
            expected = [23 + (9 * (1 - math.exp(-t / 4)) if t <= 4
                              else peak * math.exp(-(t - 4) / 4))
                        for t in (i * dt for i in range(1, 801))]
            tolerance = .005
        worst = 0.
        for i, target in enumerate(expected):
            fmu.setBoolean([2], [i < len(expected) // 2])
            fmu.doStep(i * dt, dt)
            actual = read([4])[0]
            assert math.isfinite(actual)
            worst = max(worst, abs(actual - target))
        print(f"{archive.name} passed XML validation. Maximum error was {worst:.6g} K.")
        assert worst < tolerance
        fmu.terminate()
    finally:
        fmu.freeInstance()


def main(executable):
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([executable, "[item901]", "--rng-seed", "901"], check=True,
                       env=dict(os.environ, KR_THERMAL_FIXTURES=tmp))
        for version in (2, 3):
            for model in ("thermal", "board"):
                check(Path(tmp), model, version)


if __name__ == "__main__":
    main(sys.argv[1])
