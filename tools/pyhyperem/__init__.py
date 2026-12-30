# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Headless EM and channel analysis. IPC is only loaded by explicit request."""
from .project import (
    Board, CutoutBuilder, FieldsCalculator, FloquetPort, LumpedPort, OptimetricsStudy,
    Project, SerdesChannel, Setup, StackupMaterials, TouchstoneNetwork, VerificationSuite,
    WavePort, assert_converged, assert_passive, assert_s_mask,
)

__all__ = [
    "Board", "CutoutBuilder", "FieldsCalculator", "FloquetPort", "LumpedPort",
    "OptimetricsStudy", "Project", "SerdesChannel", "Setup", "StackupMaterials",
    "TouchstoneNetwork", "VerificationSuite", "WavePort", "assert_converged",
    "assert_passive", "assert_s_mask",
]
