#!/usr/bin/env python3

import importlib.util
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location(
    "sekiro_transform_probe", ROOT / "tools" / "sekiro_transform_probe.py"
)
assert SPEC is not None and SPEC.loader is not None
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


class TransformProbeTests(unittest.TestCase):
    def test_signature_and_rip_target(self) -> None:
        instruction_address = 0x140001000
        target = 0x143D7A1E0
        displacement = target - (instruction_address + 7)
        instruction = bytes.fromhex("48 8B 35") + displacement.to_bytes(
            4, "little", signed=True
        )
        blob = b"prefix" + instruction + bytes.fromhex("44 0F 28 18") + b"suffix"
        self.assertEqual(MODULE.find_signature(blob), [6])
        self.assertEqual(MODULE.decode_rip_target(instruction_address, instruction), target)

    def test_signature_requires_exact_suffix(self) -> None:
        blob = bytes.fromhex("48 8B 35 01 02 03 04 44 0F 28 19")
        self.assertEqual(MODULE.find_signature(blob), [])

    def test_plausibility_rejects_nonfinite_and_extreme_values(self) -> None:
        self.assertTrue(MODULE.plausible([1.0, -2.0, 3.0]))
        self.assertFalse(MODULE.plausible([float("nan")]))
        self.assertFalse(MODULE.plausible([1_000_001.0]))


if __name__ == "__main__":
    unittest.main()
