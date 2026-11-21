#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""Validate the complete six-target release set and write the release metadata.

Each target has one binary archive carrying both libadbhid flavours (shared
and static). After every archive and its embedded SPDX document are checked,
this writes the one release SBOM that describes them all, then
release-manifest.json and SHA256SUMS.
"""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import struct
import sys
import tarfile
import zipfile

import generate_spdx
import glibc_versions
import package_source
import pkg_config_metadata


TARGETS = (
    ("linux", "x86_64", "ubuntu22.04", ".tar.gz"),
    ("linux", "aarch64", "ubuntu22.04", ".tar.gz"),
    ("windows", "x86_64", "", ".zip"),
    ("windows", "arm64", "", ".zip"),
    ("macos", "arm64", "", ".tar.gz"),
    ("macos", "x86_64", "", ".tar.gz"),
)
# Platforms whose archives are .tar.gz; Windows alone ships .zip.
TAR_PLATFORMS = ("linux", "macos")
COMPONENTS = generate_spdx.COMPONENTS
EMBEDDED_SPDX_NAME = generate_spdx.SPDX_NAME


class CollectionError(RuntimeError):
    pass


def platform_part(platform: str, arch: str, qualifier: str) -> str:
    return f"{platform}-{arch}" + (f"-{qualifier}" if qualifier else "")


def expected_release_asset_names(version: str) -> frozenset[str]:
    """Return the exact set of files uploaded to one GitHub Release."""
    names = {
        package_source.source_archive_name(version),
        generate_spdx.release_sbom_name(version),
        "release-manifest.json",
        "SHA256SUMS",
    }
    for platform, arch, _qualifier, _extension in TARGETS:
        names.add(generate_spdx.release_archive_name(version, platform, arch))
    return frozenset(names)


def sha256(path: Path) -> str:
    hasher = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            hasher.update(block)
    return hasher.hexdigest()


def archive_members(path: Path) -> set[str]:
    expected_root = path.name.removesuffix(".tar.gz").removesuffix(".zip")
    if path.name.endswith(".tar.gz"):
        with tarfile.open(path, "r:gz") as archive:
            selected = [member for member in archive.getmembers() if member.isfile() or member.issym()]
            for member in selected:
                if member.issym():
                    target = PurePosixPath(member.linkname)
                    if target.is_absolute() or ".." in target.parts:
                        raise CollectionError(f"unsafe symlink in {path.name}: {member.name} -> {member.linkname}")
            raw = [member.name for member in selected]
    else:
        with zipfile.ZipFile(path) as archive:
            raw = [member.filename for member in archive.infolist() if not member.is_dir()]
    normalized: set[str] = set()
    for member in raw:
        parts = PurePosixPath(member).parts
        if len(parts) < 2 or parts[0] in ("", ".", "..") or ".." in parts:
            raise CollectionError(f"unsafe or rootless archive member in {path.name}: {member}")
        if parts[0] != expected_root:
            raise CollectionError(f"{path.name}: unexpected top-level directory {parts[0]}")
        normalized.add(PurePosixPath(*parts[1:]).as_posix())
    if len(normalized) != len(raw):
        raise CollectionError(f"{path.name}: duplicate archive member")
    return normalized


def archive_bytes(path: Path, relative: str) -> bytes:
    root = path.name.removesuffix(".tar.gz").removesuffix(".zip")
    member_name = f"{root}/{relative}"
    if path.name.endswith(".tar.gz"):
        with tarfile.open(path, "r:gz") as archive:
            member = archive.getmember(member_name)
            stream = archive.extractfile(member)
            if stream is None:
                raise CollectionError(f"{path.name}: {relative} is not a regular file")
            return stream.read()
    with zipfile.ZipFile(path) as archive:
        return archive.read(member_name)


def shared_runtime(path: Path, platform: str) -> tuple[str, bytes]:
    root = path.name.removesuffix(".tar.gz").removesuffix(".zip")
    if platform in TAR_PLATFORMS:
        runtime_pattern = (
            r"libadbhid\.so\.[0-9]+\.[0-9]+\.[0-9]+"
            if platform == "linux"
            else r"libadbhid\.[0-9]+\.[0-9]+\.[0-9]+\.dylib"
        )
        with tarfile.open(path, "r:gz") as archive:
            matches = [
                member
                for member in archive.getmembers()
                if member.isfile()
                and re.fullmatch(
                    rf"{re.escape(root)}/lib/{runtime_pattern}",
                    member.name,
                )
            ]
            if len(matches) != 1:
                raise CollectionError(
                    f"{path.name}: expected exactly one regular versioned libadbhid shared library"
                )
            stream = archive.extractfile(matches[0])
            if stream is None:
                raise CollectionError(f"{path.name}: shared object is not extractable")
            return PurePosixPath(matches[0].name).name, stream.read()
    with zipfile.ZipFile(path) as archive:
        member = f"{root}/bin/adbhid.dll"
        try:
            info = archive.getinfo(member)
        except KeyError as error:
            raise CollectionError(f"{path.name}: adbhid.dll is missing") from error
        if info.is_dir():
            raise CollectionError(f"{path.name}: adbhid.dll is not a regular file")
        return "adbhid.dll", archive.read(member)


def validate_shared_runtime(path: Path, platform: str, arch: str) -> None:
    """Require the archive's libadbhid shared library to match its target."""
    name, data = shared_runtime(path, platform)
    try:
        validate_runtime_architecture(data, platform, arch)
    except CollectionError as error:
        raise CollectionError(f"{path.name}: {name}: {error}") from error


def validate_runtime_architecture(data: bytes, platform: str, arch: str) -> None:
    if platform == "linux":
        if len(data) < 20 or data[:4] != b"\x7fELF":
            raise CollectionError("direct Linux runtime is not an ELF object")
        if data[4] != 2 or data[5] != 1:
            raise CollectionError("direct Linux runtime is not little-endian ELF64")
        object_type, machine = struct.unpack_from("<HH", data, 16)
        expected_machine = {"x86_64": 62, "aarch64": 183}[arch]
        if object_type != 3 or machine != expected_machine:
            raise CollectionError(
                f"direct Linux runtime has ELF type/machine {object_type}/{machine}, "
                f"expected ET_DYN/{expected_machine}"
            )
        return

    if platform == "macos":
        # Thin little-endian Mach-O 64 dynamic library (MH_MAGIC_64, MH_DYLIB).
        if len(data) < 16 or data[:4] != b"\xcf\xfa\xed\xfe":
            raise CollectionError("direct macOS runtime is not a thin 64-bit Mach-O object")
        cpu_type, _, file_type = struct.unpack_from("<iiI", data, 4)
        expected_cpu = {"x86_64": 0x01000007, "arm64": 0x0100000C}[arch]
        if cpu_type != expected_cpu or file_type != 6:
            raise CollectionError(
                f"direct macOS runtime has Mach-O cpu/file type {cpu_type:#x}/{file_type}, "
                f"expected {expected_cpu:#x}/6 (MH_DYLIB)"
            )
        return

    if len(data) < 0x40 or data[:2] != b"MZ":
        raise CollectionError("direct Windows runtime has no DOS/PE header")
    pe_offset = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_offset > len(data) - 26 or data[pe_offset : pe_offset + 4] != b"PE\0\0":
        raise CollectionError("direct Windows runtime has no valid PE signature")
    machine = struct.unpack_from("<H", data, pe_offset + 4)[0]
    characteristics = struct.unpack_from("<H", data, pe_offset + 22)[0]
    optional_magic = struct.unpack_from("<H", data, pe_offset + 24)[0]
    expected_machine = {"x86_64": 0x8664, "arm64": 0xAA64}[arch]
    if machine != expected_machine or optional_magic != 0x20B or characteristics & 0x2000 == 0:
        raise CollectionError(
            "direct Windows runtime is not the expected PE32+ DLL architecture"
        )


def _one(members: set[str], pattern: str) -> int:
    return sum(re.fullmatch(pattern, name) is not None for name in members)


def require_layout(
    path: Path,
    platform: str,
    arch: str,
    version: str,
    source_sha: str,
    created_epoch: int,
) -> str:
    """Require one archive to carry both flavours and its license material."""
    members = archive_members(path)
    required = {
        "include/adbhid.h",
        "include/adbhid.hpp",
        "lib/cmake/adbhid/adbhid-config.cmake",
        "lib/cmake/adbhid/adbhid-config-version.cmake",
        "lib/pkgconfig/adbhid.pc",
        "lib/pkgconfig/adbhid-static.pc",
        "share/doc/libadbhid/LICENSE",
        "share/doc/libadbhid/NOTICE",
        "share/doc/libadbhid/CHANGELOG.md",
        "share/doc/libadbhid/THIRD_PARTY_NOTICES.md",
        "share/doc/libadbhid/build-metadata.json",
        EMBEDDED_SPDX_NAME,
    }
    if platform == "linux":
        required.add("share/doc/libadbhid/glibc-requirements.json")
    missing = sorted(required - members)
    if missing:
        raise CollectionError(f"{path.name}: missing {', '.join(missing)}")
    for component in COMPONENTS:
        target_export = f"lib/cmake/adbhid/adbhid-{component}-targets.cmake"
        target_configs = {
            name
            for name in members
            if re.fullmatch(
                rf"lib/cmake/adbhid/adbhid-{component}-targets-[^/]+\.cmake",
                name,
            )
        }
        if target_export not in members or len(target_configs) != 1:
            raise CollectionError(
                f"{path.name}: incomplete CMake {component} target exports"
            )
    try:
        pkg_config_metadata.validate_relocatable(
            archive_bytes(path, "lib/pkgconfig/adbhid.pc"),
            label=f"{path.name}: adbhid.pc",
            expected_name="libadbhid",
            expected_version=version,
            expected_url=package_source.REPOSITORY_URL,
            expected_library="adbhid",
            expected_requires_private=None,
            expected_private_libraries=None,
        )
        pkg_config_metadata.validate_relocatable(
            archive_bytes(path, "lib/pkgconfig/adbhid-static.pc"),
            label=f"{path.name}: adbhid-static.pc",
            expected_name="libadbhid static",
            expected_version=version,
            expected_url=package_source.REPOSITORY_URL,
            expected_library="adbhid_static",
            expected_requires_private=None,
            expected_private_libraries=(
                ("-lstdc++", "-lc++") if platform in TAR_PLATFORMS else None
            ),
        )
    except (KeyError, pkg_config_metadata.PkgConfigError) as error:
        raise CollectionError(f"{path.name}: invalid pkg-config metadata: {error}") from error
    if platform == "linux":
        okay = (
            _one(members, r"lib/libadbhid\.so\.[0-9]+\.[0-9]+\.[0-9]+") == 1
            and "lib/libadbhid_static.a" in members
        )
    elif platform == "macos":
        okay = (
            _one(members, r"lib/libadbhid\.[0-9]+\.[0-9]+\.[0-9]+\.dylib") == 1
            and "lib/libadbhid_static.a" in members
        )
    else:
        okay = (
            {"bin/adbhid.dll", "lib/adbhid.lib", "lib/adbhid_static.lib"}.issubset(members)
        )
    if not okay:
        raise CollectionError(
            f"{path.name}: expected {platform} shared and static library files are missing"
        )
    validate_shared_runtime(path, platform, arch)

    try:
        metadata = json.loads(archive_bytes(path, "share/doc/libadbhid/build-metadata.json"))
    except (KeyError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise CollectionError(f"{path.name}: invalid build metadata: {error}") from error
    if not isinstance(metadata, dict):
        raise CollectionError(f"{path.name}: build metadata is not an object")
    expected = {
        "schema": 1,
        "name": "libadbhid",
        "version": version,
        "platform": platform,
        "architecture": arch,
        "components": list(COMPONENTS),
        "repository": package_source.REPOSITORY_URL,
        "release_download_url": generate_spdx.release_download_url(
            version, platform, arch
        ),
        "source_commit": source_sha,
        "source_date_epoch": created_epoch,
    }
    differing = {key: (metadata.get(key), value) for key, value in expected.items() if metadata.get(key) != value}
    if "variant" in metadata:
        differing["variant"] = (metadata["variant"], None)
    if differing:
        raise CollectionError(f"{path.name}: build metadata mismatch: {differing}")
    glibc_maximum_required = ""
    if platform == "linux":
        try:
            glibc_document = json.loads(
                archive_bytes(path, "share/doc/libadbhid/glibc-requirements.json")
            )
        except (KeyError, UnicodeDecodeError, json.JSONDecodeError) as error:
            raise CollectionError(
                f"{path.name}: invalid glibc requirements document: {error}"
            ) from error
        root = path.name.removesuffix(".tar.gz")
        with tarfile.open(path, "r:gz") as archive:
            expected_glibc_paths = {
                PurePosixPath(member.name).relative_to(root).as_posix()
                for member in archive.getmembers()
                if member.isfile()
                and PurePosixPath(member.name).parent == PurePosixPath(root, "lib")
                and ".so" in PurePosixPath(member.name).name
            }
        try:
            glibc_maximum_required = glibc_versions.validate_document(
                glibc_document,
                expected_paths=expected_glibc_paths,
            )
        except glibc_versions.GlibcVersionError as error:
            raise CollectionError(f"{path.name}: {error}") from error
        if (
            metadata.get("glibc_baseline") != glibc_versions.BASELINE
            or metadata.get("glibc_maximum_required") != glibc_maximum_required
        ):
            raise CollectionError(
                f"{path.name}: build metadata has inconsistent glibc requirements"
            )
    return glibc_maximum_required


def validate_embedded_sbom(
    archive: Path,
    version: str,
    platform: str,
    arch: str,
    source_sha: str,
    created_epoch: int,
) -> str:
    """Check the SPDX document embedded in one archive against its contents."""
    label = f"{archive.name}: {EMBEDDED_SPDX_NAME}"
    try:
        document = json.loads(archive_bytes(archive, EMBEDDED_SPDX_NAME))
    except (KeyError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise CollectionError(f"invalid embedded SPDX document {label}: {error}") from error
    if not isinstance(document, dict):
        raise CollectionError(f"{label}: not a JSON object")
    if document.get("spdxVersion") != "SPDX-2.3" or document.get("dataLicense") != "CC0-1.0":
        raise CollectionError(f"{label}: not an SPDX-2.3 document")
    expected_name = f"libadbhid-{version}-{platform}-{arch}"
    if document.get("name") != expected_name:
        raise CollectionError(f"{label}: SPDX name is not {expected_name}")
    packages = document.get("packages", [])
    if not isinstance(packages, list):
        raise CollectionError(f"{label}: SPDX packages list is invalid")
    own = next((p for p in packages if isinstance(p, dict) and p.get("name") == "libadbhid"), None)
    if (
        own is None
        or own.get("SPDXID") != "SPDXRef-Package-libadbhid"
        or own.get("versionInfo") != version
        or own.get("filesAnalyzed") is not True
    ):
        raise CollectionError(f"{label}: incomplete libadbhid package record")
    if own.get("sourceInfo") != f"Git commit {source_sha}":
        raise CollectionError(f"{label}: SPDX source commit is inconsistent")
    if own.get("homepage") != package_source.REPOSITORY_URL:
        raise CollectionError(f"{label}: SPDX homepage is not the canonical repository")
    expected_download = generate_spdx.release_download_url(version, platform, arch)
    if own.get("downloadLocation") != expected_download:
        raise CollectionError(
            f"{label}: SPDX download location is not the exact release asset"
        )
    if own.get("packageFileName") != archive.name:
        raise CollectionError(f"{label}: SPDX package file name is inconsistent")
    if len(packages) != 1:
        raise CollectionError(f"{label}: an archive SPDX must contain only libadbhid")
    created = datetime.fromtimestamp(created_epoch, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    creation_info = document.get("creationInfo")
    if not isinstance(creation_info, dict) or creation_info.get("created") != created:
        raise CollectionError(f"{label}: SPDX creation time is inconsistent")

    members = archive_members(archive)
    expected_files = members - {EMBEDDED_SPDX_NAME}
    listed = document.get("files")
    if not isinstance(listed, list) or not all(isinstance(item, dict) for item in listed):
        raise CollectionError(f"{label}: SPDX files list is invalid")
    listed_names = [str(item.get("fileName", "")) for item in listed]
    if not all(name.startswith("./") for name in listed_names):
        raise CollectionError(f"{label}: SPDX file names must start with ./")
    normalized_names = [name.removeprefix("./") for name in listed_names]
    if len(normalized_names) != len(set(normalized_names)) or set(normalized_names) != expected_files:
        raise CollectionError(f"{label}: SPDX file list differs from archive contents")
    sha1_values = []
    expected_file_ids: set[str] = set()
    observed_licenses: set[str] = set()
    for item, relative in zip(listed, normalized_names):
        expected_identifier = generate_spdx.file_id(relative)
        if item.get("SPDXID") != expected_identifier:
            raise CollectionError(
                f"{label}: SPDX identifier is inconsistent for {relative}"
            )
        expected_file_ids.add(expected_identifier)
        contents = archive_bytes(archive, relative)
        expected_checksums = {
            "SHA1": hashlib.sha1(contents).hexdigest(),
            "SHA256": hashlib.sha256(contents).hexdigest(),
        }
        checksum_entries = item.get("checksums")
        if not isinstance(checksum_entries, list):
            raise CollectionError(f"{label}: SPDX checksums are invalid for {relative}")
        checksums = {
            value.get("algorithm"): value.get("checksumValue")
            for value in checksum_entries
            if isinstance(value, dict)
        }
        if (
            checksums.get("SHA1") != expected_checksums["SHA1"]
            or checksums.get("SHA256") != expected_checksums["SHA256"]
        ):
            raise CollectionError(f"{label}: SPDX checksum mismatch for {relative}")
        license_expression, copyright_text = generate_spdx.file_license(relative)
        observed_licenses.add(license_expression)
        if (
            item.get("licenseConcluded") != license_expression
            or item.get("licenseInfoInFiles") != [license_expression]
            or item.get("copyrightText") != copyright_text
        ):
            raise CollectionError(
                f"{label}: SPDX file-level license is inconsistent for {relative}"
            )
        sha1_values.append(expected_checksums["SHA1"])
    if (
        own.get("licenseDeclared") != generate_spdx.MIT_LICENSE
        or own.get("licenseConcluded") != " AND ".join(sorted(observed_licenses))
        or own.get("licenseInfoFromFiles") != sorted(observed_licenses)
    ):
        raise CollectionError(
            f"{label}: SPDX package license summary disagrees with its files"
        )
    verification = hashlib.sha1("".join(sorted(sha1_values)).encode("ascii")).hexdigest()
    code = own.get("packageVerificationCode")
    if not isinstance(code, dict) or code.get("packageVerificationCodeValue") != verification:
        raise CollectionError(f"{label}: SPDX package verification code is inconsistent")

    relationships = document.get("relationships")
    if not isinstance(relationships, list):
        raise CollectionError(f"{label}: SPDX relationships list is invalid")
    if document.get("documentDescribes") != ["SPDXRef-Package-libadbhid"]:
        raise CollectionError(f"{label}: SPDX documentDescribes is inconsistent")

    expected_relationships = {
        ("SPDXRef-DOCUMENT", "DESCRIBES", "SPDXRef-Package-libadbhid"),
    }
    expected_relationships.update(
        ("SPDXRef-Package-libadbhid", "CONTAINS", identifier)
        for identifier in expected_file_ids
    )
    actual_relationships: list[tuple[str, str, str]] = []
    for item in relationships:
        if not isinstance(item, dict):
            raise CollectionError(f"{label}: SPDX relationship is not an object")
        element = item.get("spdxElementId")
        relation = item.get("relationshipType")
        related = item.get("relatedSpdxElement")
        if not all(isinstance(value, str) for value in (element, relation, related)):
            raise CollectionError(f"{label}: SPDX relationship is incomplete")
        actual_relationships.append((element, relation, related))
    if (
        len(actual_relationships) != len(set(actual_relationships))
        or set(actual_relationships) != expected_relationships
    ):
        raise CollectionError(
            f"{label}: SPDX relationship graph is incomplete or contains extras"
        )
    namespace = document.get("documentNamespace")
    if not isinstance(namespace, str):
        raise CollectionError(f"{label}: documentNamespace is missing")
    return namespace


def archive_record(path: Path, platform: str, arch: str) -> generate_spdx.ArchiveRecord:
    """Digest every file of one archive for the release SBOM."""
    members = archive_members(path) - {EMBEDDED_SPDX_NAME}
    root = path.name.removesuffix(".tar.gz").removesuffix(".zip")
    files: dict[str, tuple[str, str]] = {}

    def add(name: str, contents: bytes) -> None:
        relative = PurePosixPath(name).relative_to(root).as_posix()
        if relative in members:
            files[relative] = (
                hashlib.sha1(contents).hexdigest(),
                hashlib.sha256(contents).hexdigest(),
            )

    # One pass over the archive; archive_bytes() would reopen it per member.
    if path.name.endswith(".tar.gz"):
        with tarfile.open(path, "r:gz") as archive:
            for member in archive:
                if member.issym():
                    # SPDX lists the bytes a symlink resolves to, as the
                    # embedded document does for the extracted tree.
                    continue
                if member.isfile():
                    stream = archive.extractfile(member)
                    if stream is None:
                        raise CollectionError(f"{path.name}: {member.name} is not extractable")
                    add(member.name, stream.read())
            for member in archive.getmembers():
                if member.issym():
                    # tarfile resolves the link to its target member.
                    stream = archive.extractfile(member)
                    if stream is None:
                        raise CollectionError(f"{path.name}: {member.name} does not resolve")
                    add(member.name, stream.read())
    else:
        with zipfile.ZipFile(path) as archive:
            for info in archive.infolist():
                if not info.is_dir():
                    add(info.filename, archive.read(info))
    if set(files) != members:
        raise CollectionError(f"{path.name}: could not digest every archive member")
    return generate_spdx.ArchiveRecord(
        platform=platform, arch=arch, name=path.name, sha256=sha256(path), files=files
    )


def write_release_sbom(
    directory: Path,
    archives: list[generate_spdx.ArchiveRecord],
    source: generate_spdx.SourceRecord,
    *,
    version: str,
    source_sha: str,
    created_epoch: int,
) -> tuple[Path, str]:
    """Write the one release SBOM, then validate it again from its bytes."""
    path = directory / generate_spdx.release_sbom_name(version)
    try:
        document = generate_spdx.create_release_document(
            archives,
            source,
            version=version,
            source_sha=source_sha,
            created_epoch=created_epoch,
        )
        path.write_text(json.dumps(document, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        namespace = generate_spdx.validate_release_document(
            json.loads(path.read_text(encoding="utf-8")),
            archives,
            source,
            version=version,
            source_sha=source_sha,
            created_epoch=created_epoch,
        )
    except generate_spdx.SpdxError as error:
        raise CollectionError(f"{path.name}: {error}") from error
    return path, namespace


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--directory", type=Path, required=True)
    parser.add_argument("--source-root", type=Path, default=Path("."))
    parser.add_argument("--version", required=True)
    parser.add_argument("--source-sha", required=True)
    parser.add_argument("--created-epoch", type=int, required=True)
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    try:
        if re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", args.version) is None:
            raise CollectionError("version must have the exact form MAJOR.MINOR.PATCH")
        if re.fullmatch(r"[0-9a-f]{40}", args.source_sha) is None:
            raise CollectionError("source SHA must be 40 lowercase hexadecimal characters")
        records = []
        archive_records: list[generate_spdx.ArchiveRecord] = []
        expected: set[str] = set()
        source_archive = args.directory / package_source.source_archive_name(args.version)
        if not source_archive.is_file():
            raise CollectionError(
                f"required source archive is missing: {source_archive.name}"
            )
        try:
            package_source.validate_source_archive(
                source_archive,
                args.source_root,
                args.version,
                args.source_sha,
                args.created_epoch,
            )
        except package_source.SourcePackageError as error:
            raise CollectionError(f"invalid source archive: {error}") from error
        expected.add(source_archive.name)
        for platform, arch, qualifier, extension in TARGETS:
            archive_name = generate_spdx.release_archive_name(args.version, platform, arch)
            if not archive_name.endswith(extension):
                raise CollectionError("internal archive extension policy is inconsistent")
            archive = args.directory / archive_name
            expected.add(archive.name)
            if not archive.is_file():
                raise CollectionError(f"required archive is missing: {archive.name}")
            glibc_maximum_required = require_layout(
                archive,
                platform,
                arch,
                args.version,
                args.source_sha,
                args.created_epoch,
            )
            namespace = validate_embedded_sbom(
                archive,
                args.version,
                platform,
                arch,
                args.source_sha,
                args.created_epoch,
            )
            archive_records.append(archive_record(archive, platform, arch))
            records.append(
                record := {
                    "platform": platform,
                    "architecture": arch,
                    "qualifier": qualifier or None,
                    "components": list(COMPONENTS),
                    "archive": archive.name,
                    "archive_sha256": sha256(archive),
                    "embedded_spdx_sha256": hashlib.sha256(
                        archive_bytes(archive, EMBEDDED_SPDX_NAME)
                    ).hexdigest(),
                    "embedded_spdx_namespace": namespace,
                }
            )
            if platform == "linux":
                record["glibc_baseline"] = glibc_versions.BASELINE
                record["glibc_maximum_required"] = glibc_maximum_required
        sbom_path, sbom_namespace = write_release_sbom(
            args.directory,
            archive_records,
            generate_spdx.SourceRecord(name=source_archive.name, sha256=sha256(source_archive)),
            version=args.version,
            source_sha=args.source_sha,
            created_epoch=args.created_epoch,
        )
        expected.add(sbom_path.name)
        expected_uploads = expected_release_asset_names(args.version)
        if expected != expected_uploads - {"release-manifest.json", "SHA256SUMS"}:
            raise CollectionError("internal release asset-name policy is inconsistent")
        present = {
            path.name
            for path in args.directory.iterdir()
            if path.is_file() and (path.name.startswith("libadbhid-") or path.suffix in (".zip", ".gz"))
        }
        extras = sorted(present - expected)
        if extras:
            raise CollectionError("unexpected release artifacts: " + ", ".join(extras))

        manifest = {
            "schema": 1,
            "name": "libadbhid",
            "version": args.version,
            "repository": package_source.REPOSITORY_URL,
            "release_tag": f"v{args.version}",
            "source_commit": args.source_sha,
            "created": datetime.fromtimestamp(args.created_epoch, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "source": {
                "archive": source_archive.name,
                "archive_sha256": sha256(source_archive),
                "download_url": package_source.source_download_url(args.version),
            },
            "sbom": {
                "file": sbom_path.name,
                "sha256": sha256(sbom_path),
                "namespace": sbom_namespace,
            },
            "targets": records,
        }
        manifest_path = args.directory / "release-manifest.json"
        manifest_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        checksum_files = sorted([args.directory / name for name in expected] + [manifest_path], key=lambda p: p.name)
        (args.directory / "SHA256SUMS").write_text(
            "".join(f"{sha256(path)}  {path.name}\n" for path in checksum_files), encoding="utf-8"
        )
    except (
        OSError,
        ValueError,
        KeyError,
        CollectionError,
        tarfile.TarError,
        zipfile.BadZipFile,
    ) as error:
        print(f"collect-release: error: {error}", file=sys.stderr)
        return 1
    print(
        f"collect-release: validated {len(TARGETS)} archives and 1 source archive; "
        f"wrote {generate_spdx.release_sbom_name(args.version)}, release-manifest.json and SHA256SUMS"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
