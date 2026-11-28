#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Generates the small LNK fixtures used by the environment variables
location and icon location data block integration tests.

The fixtures only contain the mandatory ShellLink header followed by extra
data blocks (EnvironmentVariableDataBlock 0xA0000001 and
IconEnvironmentDataBlock 0xA0000007). No optional section (link target
identifier, LinkInfo, StringData) is emitted so the two strings data block
reading chains can be exercised in isolation.

Both the target and the icon blocks store two on-disk representations of the
same logical string: a narrow (ANSI, code page 1252) representation in the
first 260 bytes and a UTF-16LE representation in the following 520 bytes.
Environment variable references are kept verbatim (for example "%SystemRoot%")
so the forensic value of the record does not depend on the analysis machine.

Usage:
    python3 generate_environment_variables_fixtures.py OUTPUT_DIRECTORY
"""

import os
import struct
import sys

# Header size (lnk_file_header_t) and the fixed strings data block size
# (4 bytes block size + 4 bytes signature + 260 bytes ANSI string +
# 520 bytes UTF-16 string).
HEADER_SIZE = 76
STRINGS_BLOCK_SIZE = 4 + 4 + 260 + 520

LNK_CLASS_IDENTIFIER = bytes(
    (
        0x01,
        0x14,
        0x02,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0xC0,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x46,
    )
)

# liblnk data flags (liblnk_definitions.h.in).
DATA_FLAG_HAS_ICON_LOCATION_STRING = 0x00000040
DATA_FLAG_IS_UNICODE = 0x00000080
DATA_FLAG_HAS_ENVIRONMENT_VARIABLES_LOCATION_BLOCK = 0x00000200
DATA_FLAG_HAS_ICON_LOCATION_BLOCK = 0x00004000

# liblnk data block signatures.
SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION = 0xA0000001
SIGNATURE_ICON_LOCATION = 0xA0000007

FILE_ATTRIBUTE_ARCHIVE = 0x00000020

# Deterministic, non-zero FILETIME values (100 ns ticks since 1601-01-01).
FILETIME_CREATION = 0x01CB9557D3800000
FILETIME_ACCESS = 0x01CB9557D3800000
FILETIME_MODIFICATION = 0x01CB9557D3800000


def make_header(data_flags):
    """Builds a 76 byte ShellLink header with the given data flags."""
    return (
        struct.pack(
            "<I",
            HEADER_SIZE,
        )
        + LNK_CLASS_IDENTIFIER
        + struct.pack(
            "<IIQQQIIIHHII",
            data_flags,
            FILE_ATTRIBUTE_ARCHIVE,
            FILETIME_CREATION,
            FILETIME_ACCESS,
            FILETIME_MODIFICATION,
            0,
            0,
            1,
            0,
            0,
            0,
            0,
        )
    )


def make_strings_block(
    signature, ansi_text, unicode_text, terminate_ansi=True, terminate_unicode=True
):
    """Builds a 788 byte EnvironmentVariable/IconEnvironment data block.

    When terminate_ansi or terminate_unicode is False the corresponding
    string area is filled completely, producing the "unterminated string"
    condition handled by the parser.
    """
    block = bytearray(STRINGS_BLOCK_SIZE)
    struct.pack_into("<I", block, 0, STRINGS_BLOCK_SIZE)
    struct.pack_into("<I", block, 4, signature)

    if terminate_ansi:
        if ansi_text is not None:
            encoded = ansi_text.encode("windows-1252")
            if len(encoded) >= 260:
                raise ValueError("ANSI string exceeds the 259 character limit")
            block[8 : 8 + len(encoded)] = encoded
    else:
        # No NUL terminator within the 260 byte ANSI area.
        block[8:268] = b"A" * 260

    if terminate_unicode:
        if unicode_text is not None:
            encoded = unicode_text.encode("utf-16-le")
            if len(encoded) >= 520:
                raise ValueError("UTF-16 string exceeds the 259 character limit")
            block[268 : 268 + len(encoded)] = encoded
    else:
        # No NUL terminator within the 520 byte UTF-16 area. Use 0x0055 so
        # every code unit is non-zero even in the high byte.
        block[268:788] = b"\x55\x00" * 260

    return bytes(block)


def make_string_data(text, unicode_encoded):
    """Builds an optional StringData section (CountCharacters + String)."""
    if unicode_encoded:
        encoded = text.encode("utf-16-le")
        return struct.pack("<H", len(text)) + encoded
    encoded = text.encode("windows-1252")
    return struct.pack("<H", len(encoded)) + encoded


def write_fixture(path, data_flags, blocks, string_data=b""):
    data = make_header(data_flags)
    data += string_data
    for block in blocks:
        data += block
    with open(path, "wb") as file_object:
        file_object.write(data)


def main(output_directory):
    os.makedirs(output_directory, exist_ok=True)

    # Fixture 1: both blocks carry consistent ANSI and UTF-16 representations.
    target_text = "%SystemRoot%\\system32\\cmd.exe"
    icon_text = "%SystemRoot%\\system32\\SHELL32.dll,12"
    write_fixture(
        os.path.join(output_directory, "consistent_strings.lnk"),
        DATA_FLAG_IS_UNICODE
        | DATA_FLAG_HAS_ENVIRONMENT_VARIABLES_LOCATION_BLOCK
        | DATA_FLAG_HAS_ICON_LOCATION_BLOCK,
        (
            make_strings_block(
                SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION,
                target_text,
                target_text,
            ),
            make_strings_block(
                SIGNATURE_ICON_LOCATION,
                icon_text,
                icon_text,
            ),
        ),
    )

    # Fixture 2: the ANSI and UTF-16 representations disagree on purpose.
    # The parser selects the UTF-16 representation; the ANSI text remains
    # part of the original record but is not the exposed value.
    write_fixture(
        os.path.join(output_directory, "divergent_strings.lnk"),
        DATA_FLAG_IS_UNICODE
        | DATA_FLAG_HAS_ENVIRONMENT_VARIABLES_LOCATION_BLOCK
        | DATA_FLAG_HAS_ICON_LOCATION_BLOCK,
        (
            make_strings_block(
                SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION,
                "C:\\ANSI\\TARGET%PATH%",
                "C:\\UNICODE\\TARGET%WINDIR%",
            ),
            make_strings_block(
                SIGNATURE_ICON_LOCATION,
                "C:\\ANSI\\ICON%USERPROFILE%",
                "C:\\UNICODE\\ICON%APPDATA%",
            ),
        ),
    )

    # Fixture 3: the UTF-16 areas are unterminated. The narrow strings remain
    # readable in the original records via the raw data block accessors.
    write_fixture(
        os.path.join(output_directory, "ansi_only_strings.lnk"),
        DATA_FLAG_HAS_ENVIRONMENT_VARIABLES_LOCATION_BLOCK
        | DATA_FLAG_HAS_ICON_LOCATION_BLOCK,
        (
            make_strings_block(
                SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION,
                "C:\\ANSI\\FALLBACK\\TARGET%SystemRoot%",
                None,
                terminate_unicode=False,
            ),
            make_strings_block(
                SIGNATURE_ICON_LOCATION,
                "C:\\ANSI\\FALLBACK\\ICON%SystemRoot%",
                None,
                terminate_unicode=False,
            ),
        ),
    )

    # Fixture 4: neither representation is terminated. Both reading chains
    # fail at the getter level with a runtime "value missing" error instead
    # of returning data from an unrelated record.
    write_fixture(
        os.path.join(output_directory, "unterminated_strings.lnk"),
        DATA_FLAG_HAS_ENVIRONMENT_VARIABLES_LOCATION_BLOCK
        | DATA_FLAG_HAS_ICON_LOCATION_BLOCK,
        (
            make_strings_block(
                SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION,
                None,
                None,
                terminate_ansi=False,
                terminate_unicode=False,
            ),
            make_strings_block(
                SIGNATURE_ICON_LOCATION,
                None,
                None,
                terminate_ansi=False,
                terminate_unicode=False,
            ),
        ),
    )

    # Fixture 5: an ordinary icon location StringData section (data flag
    # 0x40, IS_UNICODE set) followed by the two strings data blocks. The
    # plain icon location access path must keep its established semantics and
    # remain independent of the data block reading chains.
    icon_string_data = make_string_data(
        "C:\\Program Files\\Application\\application.exe,0",
        unicode_encoded=True,
    )
    write_fixture(
        os.path.join(output_directory, "icon_string_data.lnk"),
        DATA_FLAG_IS_UNICODE
        | DATA_FLAG_HAS_ICON_LOCATION_STRING
        | DATA_FLAG_HAS_ENVIRONMENT_VARIABLES_LOCATION_BLOCK
        | DATA_FLAG_HAS_ICON_LOCATION_BLOCK,
        (
            make_strings_block(
                SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION,
                target_text,
                target_text,
            ),
            make_strings_block(
                SIGNATURE_ICON_LOCATION,
                icon_text,
                icon_text,
            ),
        ),
        string_data=icon_string_data,
    )


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(
            "Usage: generate_environment_variables_fixtures.py OUTPUT_DIRECTORY"
        )
    main(sys.argv[1])
