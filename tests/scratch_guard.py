# SPDX-License-Identifier: Apache-2.0
"""Refuses to run checks that change the project anywhere but in a disposable scratch project.

A disposable project is one Cubase just created: besides the tracks the checks make themselves (names starting
with one of `prefixes`) it holds only tracks Cubase adds by itself (the input/output folder and buses, the folders
that group and FX channels go into) and none of them has parts or events. A song whose first bars happen to be
silent has other tracks and parts, so it is refused, whatever plays where.
"""

# track types Cubase creates in a new project or as containers for the channels the checks add
_CONTAINERS = {"folder", "output", "input", "group", "fx", "vca"}


def disposable(overview, prefixes):
    """(True, "") for a disposable project, else (False, reason)."""
    foreign = []
    for t in overview.get("tracks", []):
        name = t.get("name") or ""
        if any(name.startswith(p) for p in prefixes):
            continue
        if t.get("parts"):
            foreign.append(f"'{name}' has parts or events")
        elif t.get("type") not in _CONTAINERS:
            foreign.append(f"'{name}' is a {t.get('type')} track")
    if foreign:
        return False, ("this is not a new, empty scratch project (" + "; ".join(foreign[:3]) +
                       (" ..." if len(foreign) > 3 else "") + "). Create an empty project, never save it, and run again.")
    return True, ""
