#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""Generate and validate deterministic SPDX 2.3 JSON documents.

Two kinds are produced. Each binary archive embeds a document describing that
archive's own files (share/doc/libadbhid/libadbhid.spdx.json). The release
itself publishes one document, libadbhid-X.Y.Z.spdx.json, with one package per
binary archive (with the archive checksum and every file it contains) and a
package for the source archive they are generated from.

Normative model used here (retrieved 2026-08-27):
  * SPDX 2.3, Document Creation Information
    https://spdx.github.io/spdx-spec/v2.3/document-creation-information/
  * SPDX 2.3, Package Information (including package verification code)
    https://spdx.github.io/spdx-spec/v2.3/package-information/
  * SPDX 2.3, File Information
    https://spdx.github.io/spdx-spec/v2.3/file-information/
  * SPDX 2.3, Relationships: DESCRIBES, CONTAINS, GENERATED_FROM
    https://spdx.github.io/spdx-spec/v2.3/relationships-between-SPDX-elements/
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import sys
import uuid

import package_source


SPDX_NAME = "share/doc/libadbhid/libadbhid.spdx.json"
MIT_LICENSE = "MIT"
FIRST_PARTY_COPYRIGHT = "Copyright (c) 2026 libadbhid contributors"

class SpdxError(RuntimeError):
    pass


def file_license(relative: str) -> tuple[str, str]:
    """Return the (license expression, copyright text) of one packaged file.

    Every packaged file is first-party and MIT: the library has no third-party
    code, and neither adb nor the NDK is redistributed. The per-file record is
    kept so a downstream scanner does not have to assume it.
    """
    del relative
    return MIT_LICENSE, FIRST_PARTY_COPYRIGHT


RELEASE_TARGETS = {
    "linux": ("x86_64", "aarch64"),
    "macos": ("x86_64", "arm64"),
    "windows": ("x86_64", "arm64"),
}
# Every binary archive carries both libadbhid flavours (shared and static);
# the CMake package exposes them as these find_package() components.
COMPONENTS = ("shared", "static")


def release_archive_root(version: str, platform: str, arch: str) -> str:
    """Return the archive's top-level directory, which is also its base name."""
    if platform not in RELEASE_TARGETS or arch not in RELEASE_TARGETS[platform]:
        raise SpdxError(f"unsupported release target: {platform}/{arch}")
    if platform == "linux":
        return f"libadbhid-{version}-linux-{arch}-ubuntu22.04"
    return f"libadbhid-{version}-{platform}-{arch}"


def release_archive_name(version: str, platform: str, arch: str) -> str:
    extension = ".zip" if platform == "windows" else ".tar.gz"
    return release_archive_root(version, platform, arch) + extension


def release_download_url(version: str, platform: str, arch: str) -> str:
    archive = release_archive_name(version, platform, arch)
    return (
        f"{package_source.REPOSITORY_URL}/releases/download/v{version}/{archive}"
    )


def release_sbom_name(version: str) -> str:
    """Return the name of the one SPDX document that describes a release."""
    return f"libadbhid-{version}.spdx.json"


def digest(path: Path, algorithm: str) -> str:
    hasher = hashlib.new(algorithm)
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            hasher.update(block)
    return hasher.hexdigest()


def package_files(root: Path) -> list[Path]:
    return sorted(
        (path for path in root.rglob("*") if path.is_file() and path.relative_to(root).as_posix() != SPDX_NAME),
        key=lambda item: item.relative_to(root).as_posix(),
    )


def verification_code(files: list[Path]) -> str:
    values = sorted(digest(path, "sha1").lower() for path in files)
    return hashlib.sha1("".join(values).encode("ascii")).hexdigest()


def file_id(relative: str) -> str:
    token = re.sub(r"[^A-Za-z0-9.-]", "-", relative)
    suffix = hashlib.sha1(relative.encode("utf-8")).hexdigest()[:12]
    return f"SPDXRef-File-{token}-{suffix}"


def create_document(args: argparse.Namespace) -> dict[str, object]:
    root = args.root.resolve()
    files = package_files(root)
    if not files:
        raise SpdxError(f"package root is empty: {root}")
    created = datetime.fromtimestamp(args.created_epoch, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    identity = f"{args.version}:{args.platform}:{args.arch}:{args.source_sha}:{verification_code(files)}"
    namespace_id = uuid.uuid5(uuid.NAMESPACE_URL, identity)
    package_id = "SPDXRef-Package-libadbhid"

    spdx_files: list[dict[str, object]] = []
    relationships: list[dict[str, str]] = [
        {
            "spdxElementId": "SPDXRef-DOCUMENT",
            "relationshipType": "DESCRIBES",
            "relatedSpdxElement": package_id,
        },
    ]
    for path in files:
        relative = path.relative_to(root).as_posix()
        identifier = file_id(relative)
        license_expression, copyright_text = file_license(relative)
        spdx_files.append(
            {
                "fileName": "./" + relative,
                "SPDXID": identifier,
                "checksums": [
                    {"algorithm": "SHA1", "checksumValue": digest(path, "sha1")},
                    {"algorithm": "SHA256", "checksumValue": digest(path, "sha256")},
                ],
                "licenseConcluded": license_expression,
                "licenseInfoInFiles": [license_expression],
                "copyrightText": copyright_text,
            }
        )
        relationships.append(
            {
                "spdxElementId": package_id,
                "relationshipType": "CONTAINS",
                "relatedSpdxElement": identifier,
            }
        )

    packages: list[dict[str, object]] = [
        {
            "name": "libadbhid",
            "SPDXID": package_id,
            "versionInfo": args.version,
            "downloadLocation": release_download_url(args.version, args.platform, args.arch),
            "packageFileName": release_archive_name(args.version, args.platform, args.arch),
            "homepage": package_source.REPOSITORY_URL,
            "filesAnalyzed": True,
            "packageVerificationCode": {
                "packageVerificationCodeValue": verification_code(files),
                "packageVerificationCodeExcludedFiles": [SPDX_NAME],
            },
            "licenseConcluded": MIT_LICENSE,
            "licenseDeclared": MIT_LICENSE,
            "licenseInfoFromFiles": [MIT_LICENSE],
            "copyrightText": FIRST_PARTY_COPYRIGHT,
            "supplier": "NOASSERTION",
            "primaryPackagePurpose": "LIBRARY",
            "sourceInfo": f"Git commit {args.source_sha}",
        },
    ]

    return {
        "spdxVersion": "SPDX-2.3",
        "dataLicense": "CC0-1.0",
        "SPDXID": "SPDXRef-DOCUMENT",
        "name": f"libadbhid-{args.version}-{args.platform}-{args.arch}",
        "documentNamespace": f"https://spdx.org/spdxdocs/libadbhid-{namespace_id}",
        "creationInfo": {"created": created, "creators": ["Tool: libadbhid-generate-spdx"]},
        "documentDescribes": [package_id],
        "packages": packages,
        "files": spdx_files,
        "relationships": relationships,
    }


def validate_document(root: Path, document: dict[str, object]) -> None:
    if document.get("spdxVersion") != "SPDX-2.3" or document.get("dataLicense") != "CC0-1.0":
        raise SpdxError("document is not SPDX-2.3 JSON")
    packages = document.get("packages")
    if not isinstance(packages, list):
        raise SpdxError("packages must be a list")
    own = next((p for p in packages if isinstance(p, dict) and p.get("SPDXID") == "SPDXRef-Package-libadbhid"), None)
    if own is None or own.get("filesAnalyzed") is not True:
        raise SpdxError("libadbhid package with filesAnalyzed=true is missing")
    name = document.get("name")
    if not isinstance(name, str):
        raise SpdxError("document name is missing")
    match = re.fullmatch(
        r"libadbhid-([0-9]+\.[0-9]+\.[0-9]+)-(linux|macos|windows)-"
        r"(x86_64|aarch64|arm64)",
        name,
    )
    if match is None:
        raise SpdxError("document name does not identify a supported release target")
    version, platform, arch = match.groups()
    if own.get("versionInfo") != version:
        raise SpdxError("libadbhid package version disagrees with the SPDX document name")
    if own.get("homepage") != package_source.REPOSITORY_URL:
        raise SpdxError("libadbhid SPDX homepage is not the canonical repository")
    try:
        expected_download = release_download_url(version, platform, arch)
        expected_file_name = release_archive_name(version, platform, arch)
    except SpdxError as error:
        raise SpdxError(f"document name does not identify a supported release target: {error}") from error
    if own.get("downloadLocation") != expected_download:
        raise SpdxError("libadbhid SPDX download location is not the exact release asset")
    if own.get("packageFileName") != expected_file_name:
        raise SpdxError("libadbhid SPDX package file name is not the release archive")
    if len(packages) != 1:
        raise SpdxError("an archive SPDX document must contain exactly one package")

    files = package_files(root.resolve())
    expected = {"./" + p.relative_to(root.resolve()).as_posix(): p for p in files}
    listed = document.get("files")
    if not isinstance(listed, list):
        raise SpdxError("files must be a list")
    actual_names = [item.get("fileName") for item in listed if isinstance(item, dict)]
    if len(actual_names) != len(listed) or len(actual_names) != len(set(actual_names)):
        raise SpdxError("SPDX file list contains a malformed or duplicate record")
    if set(actual_names) != set(expected):
        raise SpdxError("SPDX file list does not match package contents")
    expected_file_ids: set[str] = set()
    observed_licenses: set[str] = set()
    for item in listed:
        assert isinstance(item, dict)
        path = expected[str(item["fileName"])]
        relative = path.relative_to(root.resolve()).as_posix()
        expected_identifier = file_id(relative)
        if item.get("SPDXID") != expected_identifier:
            raise SpdxError(f"unexpected SPDX file identifier: {item['fileName']}")
        expected_file_ids.add(expected_identifier)
        license_expression, copyright_text = file_license(relative)
        observed_licenses.add(license_expression)
        if (
            item.get("licenseConcluded") != license_expression
            or item.get("licenseInfoInFiles") != [license_expression]
            or item.get("copyrightText") != copyright_text
        ):
            raise SpdxError(f"file-level license is inconsistent: {item['fileName']}")
        checksums = {
            entry.get("algorithm"): entry.get("checksumValue")
            for entry in item.get("checksums", [])
            if isinstance(entry, dict)
        }
        if checksums.get("SHA1") != digest(path, "sha1") or checksums.get("SHA256") != digest(path, "sha256"):
            raise SpdxError(f"checksum mismatch: {item['fileName']}")
    code = own.get("packageVerificationCode")
    if not isinstance(code, dict) or code.get("packageVerificationCodeValue") != verification_code(files):
        raise SpdxError("package verification code mismatch")
    if (
        own.get("licenseDeclared") != MIT_LICENSE
        or own.get("licenseConcluded") != " AND ".join(sorted(observed_licenses))
        or own.get("licenseInfoFromFiles") != sorted(observed_licenses)
    ):
        raise SpdxError("package license summary disagrees with the file-level licenses")
    relationships = document.get("relationships")
    if not isinstance(relationships, list):
        raise SpdxError("relationships must be a list")
    if document.get("documentDescribes") != ["SPDXRef-Package-libadbhid"]:
        raise SpdxError("documentDescribes does not identify exactly libadbhid")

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
            raise SpdxError("relationship record is not an object")
        element = item.get("spdxElementId")
        relation = item.get("relationshipType")
        related = item.get("relatedSpdxElement")
        if not all(isinstance(value, str) for value in (element, relation, related)):
            raise SpdxError("relationship record is incomplete")
        actual_relationships.append((element, relation, related))
    if (
        len(actual_relationships) != len(set(actual_relationships))
        or set(actual_relationships) != expected_relationships
    ):
        raise SpdxError("SPDX relationship graph does not exactly match package contents")


@dataclass(frozen=True)
class ArchiveRecord:
    """The digests of one release archive and of every file it contains.

    ``files`` maps each path relative to the archive's top-level directory to
    its (SHA-1, SHA-256) pair. The embedded per-archive SPDX document is not
    in it, exactly as it is excluded from that document's own verification
    code.
    """

    platform: str
    arch: str
    name: str
    sha256: str
    files: dict[str, tuple[str, str]]


@dataclass(frozen=True)
class SourceRecord:
    name: str
    sha256: str


RELEASE_SOURCE_PACKAGE_ID = "SPDXRef-Package-libadbhid-source"


def release_package_id(platform: str, arch: str) -> str:
    return f"SPDXRef-Package-libadbhid-{platform}-{arch}"


def release_file_id(archive_root: str, relative: str) -> str:
    """Return a file identifier that is unique across every release archive."""
    return file_id(f"{archive_root}/{relative}")


def _code_from_sha1(values: list[str]) -> str:
    return hashlib.sha1("".join(sorted(values)).encode("ascii")).hexdigest()


def create_release_document(
    archives: list[ArchiveRecord],
    source: SourceRecord,
    *,
    version: str,
    source_sha: str,
    created_epoch: int,
) -> dict[str, object]:
    """Describe every binary archive and the source archive in one document.

    Each archive is one package with its own checksum, file list, and license
    summary. Every archive is GENERATED_FROM the source package, so the
    per-file licensing that each archive's embedded document states is kept
    here too.
    """
    if re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version) is None:
        raise SpdxError(f"unsupported release version syntax: {version!r}")
    if source.name != package_source.source_archive_name(version):
        raise SpdxError(f"source archive is {source.name!r}, not the release source archive")
    if not archives:
        raise SpdxError("a release SBOM needs at least one binary archive")
    seen_targets: set[tuple[str, str]] = set()
    for archive in archives:
        target = (archive.platform, archive.arch)
        if target in seen_targets:
            raise SpdxError(f"duplicate release archive for {archive.platform}/{archive.arch}")
        seen_targets.add(target)
        if archive.name != release_archive_name(version, archive.platform, archive.arch):
            raise SpdxError(f"{archive.name}: not the exact release archive name")

    created = datetime.fromtimestamp(created_epoch, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    describes = [RELEASE_SOURCE_PACKAGE_ID]
    packages: list[dict[str, object]] = [
        {
            "name": "libadbhid-source",
            "SPDXID": RELEASE_SOURCE_PACKAGE_ID,
            "versionInfo": version,
            "downloadLocation": package_source.source_download_url(version),
            "packageFileName": source.name,
            "checksums": [{"algorithm": "SHA256", "checksumValue": source.sha256}],
            "homepage": package_source.REPOSITORY_URL,
            "filesAnalyzed": False,
            "licenseConcluded": MIT_LICENSE,
            "licenseDeclared": MIT_LICENSE,
            "copyrightText": FIRST_PARTY_COPYRIGHT,
            "supplier": "NOASSERTION",
            "primaryPackagePurpose": "SOURCE",
            "sourceInfo": f"Git commit {source_sha}",
        }
    ]
    spdx_files: list[dict[str, object]] = []
    relationships: list[dict[str, str]] = []

    def relate(element: str, relation: str, related: str) -> None:
        relationships.append(
            {
                "spdxElementId": element,
                "relationshipType": relation,
                "relatedSpdxElement": related,
            }
        )

    for archive in sorted(archives, key=lambda item: item.name):
        package_id = release_package_id(archive.platform, archive.arch)
        archive_root = release_archive_root(version, archive.platform, archive.arch)
        if SPDX_NAME in archive.files:
            raise SpdxError(f"{archive.name}: the embedded SPDX document must not be listed")
        if not archive.files:
            raise SpdxError(f"{archive.name}: archive is empty")
        observed_licenses: set[str] = set()
        sha1_values: list[str] = []
        for relative in sorted(archive.files):
            sha1_value, sha256_value = archive.files[relative]
            identifier = release_file_id(archive_root, relative)
            license_expression, copyright_text = file_license(relative)
            observed_licenses.add(license_expression)
            sha1_values.append(sha1_value)
            spdx_files.append(
                {
                    "fileName": f"./{archive_root}/{relative}",
                    "SPDXID": identifier,
                    "checksums": [
                        {"algorithm": "SHA1", "checksumValue": sha1_value},
                        {"algorithm": "SHA256", "checksumValue": sha256_value},
                    ],
                    "licenseConcluded": license_expression,
                    "licenseInfoInFiles": [license_expression],
                    "copyrightText": copyright_text,
                }
            )
            relate(package_id, "CONTAINS", identifier)
        describes.append(package_id)
        packages.append(
            {
                "name": f"libadbhid-{archive.platform}-{archive.arch}",
                "SPDXID": package_id,
                "versionInfo": version,
                "downloadLocation": release_download_url(version, archive.platform, archive.arch),
                "packageFileName": archive.name,
                "checksums": [{"algorithm": "SHA256", "checksumValue": archive.sha256}],
                "homepage": package_source.REPOSITORY_URL,
                "filesAnalyzed": True,
                "packageVerificationCode": {
                    "packageVerificationCodeValue": _code_from_sha1(sha1_values),
                    "packageVerificationCodeExcludedFiles": [f"./{archive_root}/{SPDX_NAME}"],
                },
                "licenseConcluded": " AND ".join(sorted(observed_licenses)),
                "licenseDeclared": MIT_LICENSE,
                "licenseInfoFromFiles": sorted(observed_licenses),
                "copyrightText": FIRST_PARTY_COPYRIGHT,
                "supplier": "NOASSERTION",
                "primaryPackagePurpose": "LIBRARY",
                "sourceInfo": f"Git commit {source_sha}",
            }
        )
        relate(package_id, "GENERATED_FROM", RELEASE_SOURCE_PACKAGE_ID)

    for package_id in describes:
        relate("SPDXRef-DOCUMENT", "DESCRIBES", package_id)

    identity = ":".join(
        [version, source_sha, source.sha256]
        + [f"{archive.name}={archive.sha256}" for archive in sorted(archives, key=lambda a: a.name)]
    )
    namespace_id = uuid.uuid5(uuid.NAMESPACE_URL, identity)
    return {
        "spdxVersion": "SPDX-2.3",
        "dataLicense": "CC0-1.0",
        "SPDXID": "SPDXRef-DOCUMENT",
        "name": f"libadbhid-{version}",
        "documentNamespace": f"https://spdx.org/spdxdocs/libadbhid-{namespace_id}",
        "creationInfo": {"created": created, "creators": ["Tool: libadbhid-generate-spdx"]},
        "documentDescribes": describes,
        "packages": packages,
        "files": spdx_files,
        "relationships": relationships,
    }


def validate_release_document(
    document: object,
    archives: list[ArchiveRecord],
    source: SourceRecord,
    *,
    version: str,
    source_sha: str,
    created_epoch: int,
) -> str:
    """Require the release SBOM to describe exactly these archives.

    The named checks give a precise error for the properties that matter most
    (one checksummed package per archive); the
    final comparison with a regenerated document rejects anything else that
    differs. Returns the document namespace.
    """
    if not isinstance(document, dict):
        raise SpdxError("release SBOM is not a JSON object")
    if document.get("spdxVersion") != "SPDX-2.3" or document.get("dataLicense") != "CC0-1.0":
        raise SpdxError("release SBOM is not SPDX-2.3 JSON")
    if document.get("name") != f"libadbhid-{version}":
        raise SpdxError(f"release SBOM name is not libadbhid-{version}")
    packages = document.get("packages")
    if not isinstance(packages, list) or not all(isinstance(item, dict) for item in packages):
        raise SpdxError("release SBOM packages must be a list of objects")
    by_id = {str(item.get("SPDXID")): item for item in packages}
    if len(by_id) != len(packages):
        raise SpdxError("release SBOM contains duplicate package identifiers")
    source_package = by_id.get(RELEASE_SOURCE_PACKAGE_ID)
    if (
        source_package is None
        or source_package.get("packageFileName") != source.name
        or source_package.get("checksums")
        != [{"algorithm": "SHA256", "checksumValue": source.sha256}]
    ):
        raise SpdxError("release SBOM source package is missing or has the wrong checksum")
    for archive in archives:
        own = by_id.get(release_package_id(archive.platform, archive.arch))
        if own is None:
            raise SpdxError(f"release SBOM has no package for {archive.name}")
        if own.get("packageFileName") != archive.name or own.get("checksums") != [
            {"algorithm": "SHA256", "checksumValue": archive.sha256}
        ]:
            raise SpdxError(f"release SBOM package for {archive.name} has the wrong checksum")
    expected_ids = {RELEASE_SOURCE_PACKAGE_ID} | {
        release_package_id(archive.platform, archive.arch) for archive in archives
    }
    if set(by_id) != expected_ids:
        raise SpdxError("release SBOM packages do not exactly match the release archives")
    expected = create_release_document(
        archives,
        source,
        version=version,
        source_sha=source_sha,
        created_epoch=created_epoch,
    )
    if document != expected:
        differing = sorted(
            key for key in set(document) | set(expected) if document.get(key) != expected.get(key)
        )
        raise SpdxError(
            "release SBOM does not exactly describe the release archives: "
            + ", ".join(differing)
        )
    return str(expected["documentNamespace"])


def parser() -> argparse.ArgumentParser:
    result = argparse.ArgumentParser()
    subparsers = result.add_subparsers(dest="command", required=True)
    generate = subparsers.add_parser("generate")
    generate.add_argument("--root", type=Path, required=True)
    generate.add_argument("--output", type=Path, required=True)
    generate.add_argument("--version", required=True)
    generate.add_argument("--platform", required=True)
    generate.add_argument("--arch", required=True)
    generate.add_argument("--source-sha", required=True)
    generate.add_argument("--created-epoch", type=int, required=True)
    validate = subparsers.add_parser("validate")
    validate.add_argument("--root", type=Path, required=True)
    validate.add_argument("--input", type=Path, required=True)
    return result


def main() -> int:
    args = parser().parse_args()
    try:
        if args.command == "generate":
            document = create_document(args)
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(json.dumps(document, indent=2, sort_keys=True) + "\n", encoding="utf-8")
            validate_document(args.root, document)
        else:
            document = json.loads(args.input.read_text(encoding="utf-8"))
            validate_document(args.root, document)
    except (OSError, ValueError, json.JSONDecodeError, SpdxError) as error:
        print(f"spdx: error: {error}", file=sys.stderr)
        return 1
    print(f"spdx: {args.command} succeeded")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
