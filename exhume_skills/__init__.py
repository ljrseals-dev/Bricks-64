# exhume_skills — structured Python packaging of the Exhume Claude skill prompts.
# Original source: https://github.com/abedegno/Exhume (MIT)
# This package embeds the skill text; it does NOT re-implement the DOS/compiler tools.

from __future__ import annotations
from typing import Dict, List

from . import (
    carry_forward,
    ci_bundle,
    fingerprint_toolchain,
    firmware_verify,
    link_and_diff,
    map_binary,
    match_asm,
    match_file,
    modding_build,
    orchestrate,
    package_source_release,
    port_and_verify,
    port_prep,
    readability_pass,
    recover_linked_library,
    verify_and_merge,
)

_REGISTRY = {
    "carry-forward": carry_forward.skill,
    "ci-bundle": ci_bundle.skill,
    "fingerprint-toolchain": fingerprint_toolchain.skill,
    "firmware-verify": firmware_verify.skill,
    "link-and-diff": link_and_diff.skill,
    "map-binary": map_binary.skill,
    "match-asm": match_asm.skill,
    "match-file": match_file.skill,
    "modding-build": modding_build.skill,
    "orchestrate": orchestrate.skill,
    "package-source-release": package_source_release.skill,
    "port-and-verify": port_and_verify.skill,
    "port-prep": port_prep.skill,
    "readability-pass": readability_pass.skill,
    "recover-linked-library": recover_linked_library.skill,
    "verify-and-merge": verify_and_merge.skill,
}

def list_skills() -> List[str]:
    """Return the canonical skill names."""
    return sorted(_REGISTRY.keys())

def get_skill(name: str):
    """Return the Skill object for the given name (raises KeyError if missing)."""
    return _REGISTRY[name]

def all_skills() -> Dict[str, object]:
    return dict(_REGISTRY)

__all__ = ["list_skills", "get_skill", "all_skills"] + list(_REGISTRY.keys())
