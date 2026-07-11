#!/usr/bin/env python3
"""Create a deterministic, metadata-only inventory of analysis inputs.

The tool records paths relative to an explicit base directory, file sizes,
SHA-256 digests, and bounded PE metadata. It does not disassemble files, copy
file contents into the report, or emit absolute paths and timestamps from the
local filesystem.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import mmap
import os
from pathlib import Path
import struct
import sys
import tempfile
from typing import Any, Iterable, Sequence


SCHEMA_NAME = "sekiro-coop-input-inventory"
SCHEMA_VERSION = 1
HASH_ALGORITHM = "SHA-256"
HASH_CHUNK_SIZE = 1024 * 1024

MAX_SECTIONS = 96
MAX_C_STRING = 4096
MAX_IMPORT_MODULES = 4096
MAX_IMPORTS_PER_MODULE = 16384
MAX_TOTAL_IMPORTS = 65536
MAX_EXPORT_FUNCTIONS = 65536
MAX_EXPORT_NAMES = 65536

MACHINE_NAMES = {
    0x014C: "I386",
    0x01C0: "ARM",
    0x01C4: "ARMNT",
    0x0200: "IA64",
    0x8664: "AMD64",
    0xAA64: "ARM64",
}

SUBSYSTEM_NAMES = {
    0: "UNKNOWN",
    1: "NATIVE",
    2: "WINDOWS_GUI",
    3: "WINDOWS_CUI",
    7: "POSIX_CUI",
    9: "WINDOWS_CE_GUI",
    10: "EFI_APPLICATION",
    11: "EFI_BOOT_SERVICE_DRIVER",
    12: "EFI_RUNTIME_DRIVER",
    13: "EFI_ROM",
    14: "XBOX",
    16: "WINDOWS_BOOT_APPLICATION",
}


class InventoryError(Exception):
    """Raised for safe input collection or inventory failures."""


class PEFormatError(Exception):
    """Raised when a PE structure is malformed or exceeds parser limits."""


def _unpack_from(data: Any, fmt: str, offset: int, label: str) -> tuple[Any, ...]:
    size = struct.calcsize(fmt)
    if offset < 0 or offset + size > len(data):
        raise PEFormatError(f"{label} is outside the file")
    return struct.unpack_from(fmt, data, offset)


def _u16(data: Any, offset: int, label: str) -> int:
    return int(_unpack_from(data, "<H", offset, label)[0])


def _u32(data: Any, offset: int, label: str) -> int:
    return int(_unpack_from(data, "<I", offset, label)[0])


def _u64(data: Any, offset: int, label: str) -> int:
    return int(_unpack_from(data, "<Q", offset, label)[0])


def _ascii(raw: bytes) -> str:
    """Decode PE identifier bytes without allowing undecodable data to fail."""

    return raw.decode("ascii", errors="backslashreplace")


def _c_string(data: Any, offset: int, label: str) -> str:
    if offset < 0 or offset >= len(data):
        raise PEFormatError(f"{label} starts outside the file")
    end = min(len(data), offset + MAX_C_STRING + 1)
    raw = bytes(data[offset:end])
    terminator = raw.find(b"\0")
    if terminator < 0:
        raise PEFormatError(f"{label} is not terminated within {MAX_C_STRING} bytes")
    return _ascii(raw[:terminator])


def _raw_sha256(data: Any, offset: int, size: int, label: str) -> str:
    if offset < 0 or size < 0 or offset + size > len(data):
        raise PEFormatError(f"{label} raw data is outside the file")
    view = memoryview(data)[offset : offset + size]
    try:
        return hashlib.sha256(view).hexdigest()
    finally:
        view.release()


class _RVAMapper:
    def __init__(
        self,
        data_size: int,
        size_of_headers: int,
        sections: Sequence[dict[str, Any]],
    ) -> None:
        self._data_size = data_size
        self._size_of_headers = size_of_headers
        self._sections = sections

    def offset(self, rva: int, size: int, label: str) -> int:
        if rva < 0 or size < 0:
            raise PEFormatError(f"{label} has a negative range")

        if rva < self._size_of_headers:
            file_offset = rva
        else:
            file_offset = -1
            for section in self._sections:
                virtual_address = int(section["virtual_address"])
                raw_size = int(section["raw_size"])
                virtual_size = int(section["virtual_size"])
                span = max(raw_size, virtual_size)
                if virtual_address <= rva and rva + size <= virtual_address + span:
                    delta = rva - virtual_address
                    if delta + size > raw_size:
                        raise PEFormatError(f"{label} points into virtual-only section data")
                    file_offset = int(section["raw_offset"]) + delta
                    break
            if file_offset < 0:
                raise PEFormatError(f"{label} RVA does not map to a section")

        if file_offset + size > self._data_size:
            raise PEFormatError(f"{label} maps outside the file")
        return file_offset


def _parse_imports(
    data: Any,
    directory: tuple[int, int],
    mapper: _RVAMapper,
    is_pe32_plus: bool,
) -> list[dict[str, Any]]:
    directory_rva, directory_size = directory
    if directory_rva == 0 or directory_size == 0:
        return []

    descriptor_size = 20
    if directory_size < descriptor_size:
        raise PEFormatError("import directory is smaller than one descriptor")
    descriptor_limit = min(
        MAX_IMPORT_MODULES + 1,
        directory_size // descriptor_size,
    )
    imports: list[dict[str, Any]] = []
    total_symbols = 0
    terminated = False

    for descriptor_index in range(descriptor_limit):
        descriptor_rva = directory_rva + descriptor_index * descriptor_size
        descriptor_offset = mapper.offset(
            descriptor_rva,
            descriptor_size,
            "import descriptor",
        )
        values = _unpack_from(
            data,
            "<IIIII",
            descriptor_offset,
            "import descriptor",
        )
        original_thunk, timestamp, forwarder_chain, name_rva, first_thunk = (
            int(value) for value in values
        )
        if not any(values):
            terminated = True
            break
        if len(imports) >= MAX_IMPORT_MODULES:
            raise PEFormatError("import module count exceeds parser limit")
        if name_rva == 0:
            raise PEFormatError("import descriptor has no module name")

        module_offset = mapper.offset(name_rva, 1, "import module name")
        module_name = _c_string(data, module_offset, "import module name")
        thunk_rva = original_thunk or first_thunk
        if thunk_rva == 0:
            raise PEFormatError("import descriptor has no thunk table")

        width = 8 if is_pe32_plus else 4
        ordinal_flag = 1 << (63 if is_pe32_plus else 31)
        symbols: list[dict[str, Any]] = []
        thunk_terminated = False

        for thunk_index in range(MAX_IMPORTS_PER_MODULE + 1):
            thunk_offset = mapper.offset(
                thunk_rva + thunk_index * width,
                width,
                "import thunk",
            )
            thunk_value = (
                _u64(data, thunk_offset, "import thunk")
                if is_pe32_plus
                else _u32(data, thunk_offset, "import thunk")
            )
            if thunk_value == 0:
                thunk_terminated = True
                break
            if thunk_index >= MAX_IMPORTS_PER_MODULE:
                raise PEFormatError("imports per module exceed parser limit")
            total_symbols += 1
            if total_symbols > MAX_TOTAL_IMPORTS:
                raise PEFormatError("total import count exceeds parser limit")

            if thunk_value & ordinal_flag:
                symbols.append({"ordinal": thunk_value & 0xFFFF})
                continue

            name_rva_value = thunk_value & (ordinal_flag - 1)
            name_offset = mapper.offset(name_rva_value, 3, "import-by-name entry")
            hint = _u16(data, name_offset, "import hint")
            symbol_name = _c_string(data, name_offset + 2, "import symbol name")
            symbols.append({"hint": hint, "name": symbol_name})

        if not thunk_terminated:
            raise PEFormatError("import thunk table is not terminated")

        symbols.sort(
            key=lambda symbol: (
                0 if "name" in symbol else 1,
                str(symbol.get("name", "")).casefold(),
                int(symbol.get("ordinal", 0)),
            )
        )
        imports.append(
            {
                "descriptor_timestamp": timestamp,
                "forwarder_chain": forwarder_chain,
                "module": module_name,
                "symbols": symbols,
            }
        )

    if not terminated:
        raise PEFormatError("import descriptor table is not terminated")
    imports.sort(key=lambda item: (str(item["module"]).casefold(), str(item["module"])))
    return imports


def _parse_exports(
    data: Any,
    directory: tuple[int, int],
    mapper: _RVAMapper,
) -> dict[str, Any]:
    directory_rva, directory_size = directory
    empty = {
        "module": None,
        "symbols": [],
        "timestamp": 0,
        "version": {"major": 0, "minor": 0},
    }
    if directory_rva == 0 or directory_size == 0:
        return empty
    if directory_size < 40:
        raise PEFormatError("export directory is smaller than its header")

    directory_offset = mapper.offset(directory_rva, 40, "export directory")
    values = _unpack_from(
        data,
        "<IIHHIIIIIII",
        directory_offset,
        "export directory",
    )
    (
        _characteristics,
        timestamp,
        major_version,
        minor_version,
        module_name_rva,
        ordinal_base,
        function_count,
        name_count,
        functions_rva,
        names_rva,
        ordinals_rva,
    ) = (int(value) for value in values)

    if function_count > MAX_EXPORT_FUNCTIONS:
        raise PEFormatError("export function count exceeds parser limit")
    if name_count > MAX_EXPORT_NAMES:
        raise PEFormatError("export name count exceeds parser limit")
    if name_count and (names_rva == 0 or ordinals_rva == 0):
        raise PEFormatError("named exports have no name or ordinal table")
    if function_count and functions_rva == 0:
        raise PEFormatError("exports have no function table")

    module_name = None
    if module_name_rva:
        module_offset = mapper.offset(module_name_rva, 1, "export module name")
        module_name = _c_string(data, module_offset, "export module name")

    names_by_index: dict[int, list[str]] = {}
    for name_index in range(name_count):
        name_pointer_offset = mapper.offset(
            names_rva + name_index * 4,
            4,
            "export name pointer",
        )
        name_rva = _u32(data, name_pointer_offset, "export name pointer")
        ordinal_index_offset = mapper.offset(
            ordinals_rva + name_index * 2,
            2,
            "export name ordinal",
        )
        ordinal_index = _u16(data, ordinal_index_offset, "export name ordinal")
        if ordinal_index >= function_count:
            raise PEFormatError("export name ordinal exceeds function table")
        name_offset = mapper.offset(name_rva, 1, "export symbol name")
        name = _c_string(data, name_offset, "export symbol name")
        names_by_index.setdefault(ordinal_index, []).append(name)

    symbols: list[dict[str, Any]] = []
    directory_end = directory_rva + directory_size
    for function_index in range(function_count):
        function_offset = mapper.offset(
            functions_rva + function_index * 4,
            4,
            "export function",
        )
        function_rva = _u32(data, function_offset, "export function")
        if function_rva == 0:
            continue
        symbol: dict[str, Any] = {
            "ordinal": ordinal_base + function_index,
            "rva": function_rva,
        }
        names = sorted(names_by_index.get(function_index, []), key=lambda item: (item.casefold(), item))
        if names:
            symbol["names"] = names
        if directory_rva <= function_rva < directory_end:
            forwarder_offset = mapper.offset(function_rva, 1, "export forwarder")
            symbol["forwarder"] = _c_string(data, forwarder_offset, "export forwarder")
        symbols.append(symbol)

    return {
        "module": module_name,
        "symbols": symbols,
        "timestamp": timestamp,
        "version": {"major": major_version, "minor": minor_version},
    }


def parse_pe(data: Any) -> dict[str, Any]:
    """Parse bounded PE metadata from a bytes-like object.

    No instruction bytes, disassembly, resource payloads, or other proprietary
    contents are copied into the result.
    """

    if len(data) < 64 or bytes(data[0:2]) != b"MZ":
        raise PEFormatError("missing or truncated DOS header")
    pe_offset = _u32(data, 0x3C, "DOS e_lfanew")
    if pe_offset < 64 or pe_offset + 24 > len(data):
        raise PEFormatError("PE header offset is outside the file")
    if bytes(data[pe_offset : pe_offset + 4]) != b"PE\0\0":
        raise PEFormatError("missing PE signature")

    coff_offset = pe_offset + 4
    (
        machine,
        section_count,
        timestamp,
        _symbol_table_offset,
        _symbol_count,
        optional_size,
        characteristics,
    ) = (
        int(value)
        for value in _unpack_from(data, "<HHIIIHH", coff_offset, "COFF header")
    )
    if section_count == 0 or section_count > MAX_SECTIONS:
        raise PEFormatError(f"section count must be between 1 and {MAX_SECTIONS}")

    optional_offset = coff_offset + 20
    optional_end = optional_offset + optional_size
    if optional_size < 2 or optional_end > len(data):
        raise PEFormatError("optional header is truncated")
    optional_magic = _u16(data, optional_offset, "optional header magic")
    if optional_magic == 0x20B:
        format_name = "PE32+"
        is_pe32_plus = True
        minimum_optional_size = 112
        image_base = _u64(data, optional_offset + 24, "image base")
        directory_count_offset = optional_offset + 108
        directory_offset = optional_offset + 112
    elif optional_magic == 0x10B:
        format_name = "PE32"
        is_pe32_plus = False
        minimum_optional_size = 96
        image_base = _u32(data, optional_offset + 28, "image base")
        directory_count_offset = optional_offset + 92
        directory_offset = optional_offset + 96
    else:
        raise PEFormatError(f"unsupported optional header magic 0x{optional_magic:04x}")
    if optional_size < minimum_optional_size:
        raise PEFormatError("optional header is too short for its format")

    entry_point_rva = _u32(data, optional_offset + 16, "entry point RVA")
    section_alignment = _u32(data, optional_offset + 32, "section alignment")
    file_alignment = _u32(data, optional_offset + 36, "file alignment")
    size_of_image = _u32(data, optional_offset + 56, "image size")
    size_of_headers = _u32(data, optional_offset + 60, "header size")
    checksum = _u32(data, optional_offset + 64, "checksum")
    subsystem = _u16(data, optional_offset + 68, "subsystem")
    dll_characteristics = _u16(data, optional_offset + 70, "DLL characteristics")
    declared_directory_count = _u32(data, directory_count_offset, "data directory count")
    available_directory_count = max(0, (optional_end - directory_offset) // 8)
    if declared_directory_count > available_directory_count:
        raise PEFormatError("data directory count exceeds the optional header")

    directories: list[tuple[int, int]] = []
    for index in range(declared_directory_count):
        rva, size = _unpack_from(
            data,
            "<II",
            directory_offset + index * 8,
            "data directory",
        )
        directories.append((int(rva), int(size)))

    section_table_offset = optional_end
    section_table_size = section_count * 40
    if section_table_offset + section_table_size > len(data):
        raise PEFormatError("section table is truncated")

    sections: list[dict[str, Any]] = []
    for index in range(section_count):
        offset = section_table_offset + index * 40
        name_bytes = bytes(data[offset : offset + 8]).split(b"\0", 1)[0]
        (
            virtual_size,
            virtual_address,
            raw_size,
            raw_offset,
            relocation_offset,
            line_number_offset,
            relocation_count,
            line_number_count,
            section_characteristics,
        ) = (
            int(value)
            for value in _unpack_from(
                data,
                "<IIIIIIHHI",
                offset + 8,
                "section header",
            )
        )
        raw_digest = None
        if raw_size:
            raw_digest = _raw_sha256(
                data,
                raw_offset,
                raw_size,
                f"section {index}",
            )
        sections.append(
            {
                "characteristics": section_characteristics,
                "line_number_count": line_number_count,
                "line_number_offset": line_number_offset,
                "name": _ascii(name_bytes),
                "raw_offset": raw_offset,
                "raw_sha256": raw_digest,
                "raw_size": raw_size,
                "relocation_count": relocation_count,
                "relocation_offset": relocation_offset,
                "virtual_address": virtual_address,
                "virtual_size": virtual_size,
            }
        )

    mapper = _RVAMapper(len(data), size_of_headers, sections)
    export_directory = directories[0] if len(directories) > 0 else (0, 0)
    import_directory = directories[1] if len(directories) > 1 else (0, 0)
    warnings: list[str] = []

    try:
        exports = _parse_exports(data, export_directory, mapper)
    except PEFormatError as error:
        exports = {
            "module": None,
            "symbols": [],
            "timestamp": 0,
            "version": {"major": 0, "minor": 0},
        }
        warnings.append(f"exports: {error}")

    try:
        imports = _parse_imports(data, import_directory, mapper, is_pe32_plus)
    except PEFormatError as error:
        imports = []
        warnings.append(f"imports: {error}")

    result: dict[str, Any] = {
        "characteristics": characteristics,
        "checksum": checksum,
        "coff_timestamp": timestamp,
        "data_directories": {
            "export": {"rva": export_directory[0], "size": export_directory[1]},
            "import": {"rva": import_directory[0], "size": import_directory[1]},
        },
        "declared_data_directory_count": declared_directory_count,
        "dll_characteristics": dll_characteristics,
        "entry_point_rva": entry_point_rva,
        "exports": exports,
        "file_alignment": file_alignment,
        "format": format_name,
        "image_base": image_base,
        "imports": imports,
        "machine": {
            "name": MACHINE_NAMES.get(machine, "UNKNOWN"),
            "value": machine,
        },
        "section_alignment": section_alignment,
        "sections": sections,
        "size_of_headers": size_of_headers,
        "size_of_image": size_of_image,
        "subsystem": {
            "name": SUBSYSTEM_NAMES.get(subsystem, "UNKNOWN"),
            "value": subsystem,
        },
    }
    if warnings:
        result["warnings"] = warnings
    return result


def _same_snapshot(first: os.stat_result, second: os.stat_result) -> bool:
    return (
        first.st_size == second.st_size
        and first.st_mtime_ns == second.st_mtime_ns
        and getattr(first, "st_ino", None) == getattr(second, "st_ino", None)
    )


def _hash_file(path: Path) -> tuple[str, int, os.stat_result]:
    before = path.stat()
    digest = hashlib.sha256()
    total = 0
    with path.open("rb") as stream:
        while True:
            chunk = stream.read(HASH_CHUNK_SIZE)
            if not chunk:
                break
            total += len(chunk)
            digest.update(chunk)
    after = path.stat()
    if total != before.st_size or not _same_snapshot(before, after):
        raise InventoryError(f"input changed while hashing: {path}")
    return digest.hexdigest(), total, after


def inventory_file(path: Path, logical_path: str) -> dict[str, Any]:
    digest, size, hashed_snapshot = _hash_file(path)
    entry: dict[str, Any] = {
        "kind": "file",
        "path": logical_path,
        "sha256": digest,
        "size": size,
    }

    with path.open("rb") as stream:
        magic = stream.read(2)
    if magic != b"MZ":
        return entry

    try:
        with path.open("rb") as stream:
            mapped = mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ)
            try:
                pe = parse_pe(mapped)
            finally:
                mapped.close()
        entry["kind"] = "portable-executable"
        entry["pe"] = pe
    except PEFormatError as error:
        entry["kind"] = "invalid-portable-executable"
        entry["pe_error"] = str(error)
    after_parse = path.stat()
    if not _same_snapshot(hashed_snapshot, after_parse):
        raise InventoryError(f"input changed while parsing: {path}")
    return entry


def _walk_input(path: Path) -> Iterable[Path]:
    if path.is_symlink():
        raise InventoryError(f"symbolic links are not accepted: {path}")
    if path.is_file():
        yield path
        return
    if path.is_dir():
        children = sorted(path.iterdir(), key=lambda child: (child.name.casefold(), child.name))
        for child in children:
            yield from _walk_input(child)
        return
    raise InventoryError(f"input is not a regular file or directory: {path}")


def collect_input_files(
    base: Path,
    inputs: Sequence[Path],
    excluded_path: Path | None = None,
) -> list[tuple[str, Path]]:
    if base.is_symlink():
        raise InventoryError(f"base directory cannot be a symbolic link: {base}")
    try:
        resolved_base = base.resolve(strict=True)
    except OSError as error:
        raise InventoryError(f"cannot resolve base directory: {error}") from error
    if not resolved_base.is_dir():
        raise InventoryError("base path is not a directory")

    excluded_resolved = excluded_path.resolve(strict=False) if excluded_path else None
    files: dict[str, Path] = {}
    for supplied in inputs:
        candidate = supplied if supplied.is_absolute() else resolved_base / supplied
        if candidate.is_symlink():
            raise InventoryError(f"symbolic links are not accepted: {candidate}")
        try:
            candidate = candidate.resolve(strict=True)
        except OSError as error:
            raise InventoryError(f"cannot resolve input {supplied}: {error}") from error
        try:
            candidate.relative_to(resolved_base)
        except ValueError as error:
            raise InventoryError(f"input is outside the base directory: {supplied}") from error

        for file_path in _walk_input(candidate):
            resolved_file = file_path.resolve(strict=True)
            if excluded_resolved is not None and resolved_file == excluded_resolved:
                continue
            relative = resolved_file.relative_to(resolved_base).as_posix()
            files[relative] = resolved_file
    return sorted(files.items(), key=lambda item: item[0])


def build_manifest(
    base: Path,
    inputs: Sequence[Path],
    excluded_path: Path | None = None,
) -> dict[str, Any]:
    collected = collect_input_files(base, inputs, excluded_path)
    entries = [inventory_file(path, logical_path) for logical_path, path in collected]
    return {
        "files": entries,
        "hash_algorithm": HASH_ALGORITHM,
        "schema": SCHEMA_NAME,
        "schema_version": SCHEMA_VERSION,
        "summary": {
            "file_count": len(entries),
            "total_size": sum(int(entry["size"]) for entry in entries),
        },
    }


def serialize_manifest(manifest: dict[str, Any]) -> str:
    return json.dumps(
        manifest,
        ensure_ascii=True,
        indent=2,
        sort_keys=True,
    ) + "\n"


def _write_atomic(path: Path, content: str) -> None:
    parent = path.parent
    parent.mkdir(parents=True, exist_ok=True)
    temporary_name: str | None = None
    try:
        with tempfile.NamedTemporaryFile(
            mode="w",
            encoding="utf-8",
            newline="\n",
            dir=parent,
            prefix=f".{path.name}.",
            suffix=".tmp",
            delete=False,
        ) as stream:
            temporary_name = stream.name
            stream.write(content)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary_name, path)
        temporary_name = None
    finally:
        if temporary_name is not None:
            try:
                Path(temporary_name).unlink()
            except FileNotFoundError:
                pass


def _argument_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=(
            "Create a deterministic SHA-256 and PE metadata inventory. "
            "Inputs must be inside --base."
        )
    )
    parser.add_argument(
        "inputs",
        metavar="INPUT",
        nargs="+",
        type=Path,
        help="file or directory to inventory (may be repeated)",
    )
    parser.add_argument(
        "--base",
        type=Path,
        default=Path.cwd(),
        help="base directory used for stable relative paths (default: current directory)",
    )
    parser.add_argument(
        "-o",
        "--output",
        default="-",
        help="JSON output file, or - for stdout (default: -)",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    arguments = _argument_parser().parse_args(argv)
    output_path: Path | None
    if arguments.output == "-":
        output_path = None
    else:
        output_path = Path(arguments.output).resolve(strict=False)

    try:
        manifest = build_manifest(arguments.base, arguments.inputs, output_path)
        content = serialize_manifest(manifest)
        if output_path is None:
            sys.stdout.write(content)
        else:
            _write_atomic(output_path, content)
    except (InventoryError, OSError) as error:
        print(f"inventory_inputs: error: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
