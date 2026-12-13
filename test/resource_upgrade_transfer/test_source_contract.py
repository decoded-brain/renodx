#!/usr/bin/env python3

import argparse
from pathlib import Path


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def section(source: str, begin: str, end: str) -> str:
    begin_index = source.index(begin)
    end_index = source.index(end, begin_index)
    return source[begin_index:end_index]


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--header", required=True, type=Path)
    args = parser.parse_args()

    source = args.header.read_text(encoding="utf-8")
    reporter = section(
        source,
        "inline void ReportIncompatibleTransfer(",
        "static thread_local renodx::utils::resource::ResourceUpgradeInfo*",
    )
    require(
        "reshade::log::level::warning" in reporter
        and "passing through the native operation" in reporter,
        "incompatible transfers must emit a release-visible native-fallback warning",
    )
    require(
        "callback(info);" in reporter,
        "incompatible transfers must notify the optional game-local revocation callback",
    )
    require(
        "RegisterOnIncompatibleTransferCallback" in source
        and "UnregisterOnIncompatibleTransferCallback" in source,
        "the incompatible-transfer callback API must remain symmetric",
    )

    copy = section(
        source,
        "inline bool OnCopyResource(",
        "inline bool OnUpdateDescriptorTables(",
    )
    copy_failure = copy[copy.rindex("ReportIncompatibleTransfer({") :]
    require(
        "IncompatibleTransferOperation::COPY_RESOURCE" in copy_failure,
        "OnCopyResource must report an incompatible redirected copy",
    )
    require(
        "return false;" in copy_failure and "return true;" not in copy_failure,
        "OnCopyResource must pass through instead of suppressing an incompatible copy",
    )

    resolve = section(
        source,
        "inline bool OnResolveTextureRegion(",
        "inline void OnBarrier(",
    )
    resolve_failure = resolve[resolve.rindex("ReportIncompatibleTransfer({") :]
    require(
        "IncompatibleTransferOperation::RESOLVE_TEXTURE_REGION" in resolve_failure,
        "OnResolveTextureRegion must report an incompatible redirected resolve",
    )
    require(
        "return false;" in resolve_failure and "return true;" not in resolve_failure,
        "OnResolveTextureRegion must pass through instead of suppressing an incompatible resolve",
    )
    require(
        "assert(false)" not in resolve_failure,
        "the resolve fail-open path must not abort debug builds",
    )

    print("resource-upgrade copy/resolve fail-open source contract passed")


if __name__ == "__main__":
    main()
