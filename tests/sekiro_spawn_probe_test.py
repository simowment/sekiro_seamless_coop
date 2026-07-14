#!/usr/bin/env python3

import importlib.util
import sys
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]

# Load sekiro_transform_probe first and register it in sys.modules so that
# sekiro_spawn_probe's "from sekiro_transform_probe import ..." resolves.
SPEC_TP = importlib.util.spec_from_file_location(
    "sekiro_transform_probe", ROOT / "tools" / "sekiro_transform_probe.py"
)
assert SPEC_TP is not None and SPEC_TP.loader is not None
MODULE_TP = importlib.util.module_from_spec(SPEC_TP)
sys.modules["sekiro_transform_probe"] = MODULE_TP
SPEC_TP.loader.exec_module(MODULE_TP)

# Load sekiro_spawn_probe.
SPEC = importlib.util.spec_from_file_location(
    "sekiro_spawn_probe", ROOT / "tools" / "sekiro_spawn_probe.py"
)
assert SPEC is not None and SPEC.loader is not None
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


class SpawnProbeDecodeRel32CallTests(unittest.TestCase):
    """decode_rel32_call — success and rejection."""

    def test_decode_rel32_call_success(self) -> None:
        target = MODULE.decode_rel32_call(
            0x140A7A275, bytes.fromhex("E8 76 07 00 00")
        )
        self.assertEqual(target, 0x140A7A9F0)

    def test_decode_rel32_call_rejects_non_call(self) -> None:
        with self.assertRaises(MODULE.ProbeError):
            MODULE.decode_rel32_call(
                0x140A7A275, bytes.fromhex("E9 76 07 00 00")
            )

    def test_decode_rel32_call_rejects_wrong_length(self) -> None:
        with self.assertRaises(MODULE.ProbeError):
            MODULE.decode_rel32_call(0x140A7A275, b"")

        with self.assertRaises(MODULE.ProbeError):
            MODULE.decode_rel32_call(0x140A7A275, bytes.fromhex("E8 76 07 00"))

        with self.assertRaises(MODULE.ProbeError):
            MODULE.decode_rel32_call(
                0x140A7A275, bytes.fromhex("E8 76 07 00 00 00")
            )


class SpawnProbeConstantsTests(unittest.TestCase):
    """PlayerDebugSession constants match the supported Sekiro 1.06 build."""

    def test_constants(self) -> None:
        self.assertEqual(MODULE.UPDATE_CALLSITE_RVA, 0xA7A275)
        self.assertEqual(MODULE.EXPECTED_UPDATE_TARGET_RVA, 0xA7A9F0)
        self.assertEqual(MODULE.PLAYER_DEBUG_SESSION_VTABLE_RVA, 0x2B86048)
        self.assertEqual(MODULE.PLAYER_DEBUG_SESSION_TYPE_DESCRIPTOR_RVA, 0x3CE96C0)
        self.assertEqual(MODULE.PLAYER_DEBUG_SESSION_SINGLETON_RVA, 0x3D93618)
        self.assertEqual(
            MODULE.PLAYER_DEBUG_SESSION_TYPE_NAME,
            ".?AVPlayerDebugSession@NS_SPRJ@@",
        )
        self.assertEqual(
            MODULE.PLAYER_DEBUG_SESSION_METHOD_RVAS,
            (
                0x1061600,
                0x1061810,
                0x1061910,
                0x10618A0,
                0x1061880,
                0x1061870,
                0x1061700,
                0x10617C0,
                0x1061780,
                0x10616F0,
                0x1061800,
                0x1061670,
            ),
        )


class SpawnProbeSingletonVtableCheckTests(unittest.TestCase):
    """Singleton first-pointer vtable validation via observe_player_debug_session."""

    def test_observe_happy_path(self) -> None:
        """observe_player_debug_session returns observed state with expected vtable."""
        from unittest.mock import MagicMock
        reader = MagicMock()
        reader.base = 0x140000000

        def u64_side_effect(addr: int) -> int:
            SINGLETON_ADDR = reader.base + MODULE.PLAYER_DEBUG_SESSION_SINGLETON_RVA
            INSTANCE_ADDR = reader.base + 0x1000
            LOOKUP = {
                SINGLETON_ADDR: INSTANCE_ADDR,
                INSTANCE_ADDR: reader.base + MODULE.PLAYER_DEBUG_SESSION_VTABLE_RVA,
                INSTANCE_ADDR + 0x408: 0x20,
                INSTANCE_ADDR + 0x414: 0,
                INSTANCE_ADDR + 0x418: 1,
                INSTANCE_ADDR + 0x420: 0,
            }
            return LOOKUP[addr]

        def read_side_effect(addr: int, size: int) -> bytes:
            INSTANCE_ADDR = reader.base + 0x1000
            if addr == INSTANCE_ADDR + 0x41C:
                return b"\x00"
            if addr == INSTANCE_ADDR + 0x414:
                return (0).to_bytes(4, "little")
            if addr == INSTANCE_ADDR + 0x418:
                return (1).to_bytes(4, "little")
            if addr == INSTANCE_ADDR + 0x420:
                return (0).to_bytes(4, "little")
            if addr == INSTANCE_ADDR + 0x408:
                return (0x20).to_bytes(8, "little")
            raise KeyError(f"unexpected read address 0x{addr:X} size={size}")

        reader.u64.side_effect = u64_side_effect
        reader.read.side_effect = read_side_effect
        result = MODULE.observe_player_debug_session(reader)
        self.assertEqual(result["state"], "observed")
        self.assertEqual(
            result["expected_vtable"],
            f"0x{reader.base + MODULE.PLAYER_DEBUG_SESSION_VTABLE_RVA:X}",
        )

    def test_observe_rejects_wrong_first_ptr(self) -> None:
        """When the first pointer does not match the expected vtable,
        observe_player_debug_session raises ProbeError."""
        from unittest.mock import MagicMock
        reader = MagicMock()
        reader.base = 0x140000000
        reader.u64.side_effect = lambda addr: {
            reader.base + MODULE.PLAYER_DEBUG_SESSION_SINGLETON_RVA: reader.base + 0x1000,
            0x140001000: 0xBEEF,  # wrong vtable
        }[addr]
        with self.assertRaises(MODULE.ProbeError):
            MODULE.observe_player_debug_session(reader)


if __name__ == "__main__":
    unittest.main()
