# ADR-0011 · Desktop profile compatibility

**Accepted · December 12, 2026**

## Context

The text interface loads a named profile through the full preference parser. The desktop lists profiles, edits a subset of their settings, and sends explicit roots and preferences for each pair. A profile with `path = inside.txt` could therefore expose other files in a desktop comparison. Saving it could discard both the path restriction and directives such as `nodeletion`. Adding a filter from a comparison can trigger an automatic save.

## Decision

- Keep the normal named-profile loader available for CLI workflows. The desktop can edit only the [supported subset](../MIGRATION.md#profiles). Decline unsupported configurations as a whole.
- Have the engine report `gui_compatible` in profile summaries. Require an explicit true in the desktop before selecting a configuration, including double-click to compare.
- Report the [reasons](0005-ipc-json-rpc-protocol.md#protocol-version-2-surface) for a refusal, so that the desktop can name the settings and lines.
- Allow the [automatically created default profile](../../src/uicommon.ml#L1031) to start a blank configuration if the regular file contains only whitespace and ordinary comments. Check the original lines because optional includes may expand to nothing and GUI comments can carry settings. Any directive or GUI metadata requires the normal two-root validation. Use new-configuration exclusions and suppress automatic saves until the user explicitly saves a pair.
- Check the destination file again in both IPC write methods, including overwrite requests. Reject unsupported files. Flush a private staging file in the same directory, close it and rename it over the target. Report automatic save failures.
- Treat desktop-only comments as part of the GUI format. The CLI does not apply additional pairs, mode or date and size filters stored in them.

## Consequences

Advanced profiles remain CLI-only. Preserving arbitrary preferences while editing multiple folder pairs would require defining how each directive applies to each pair. The current approach avoids guessing. Supported profiles are regenerated, so ordinary comments and formatting may be lost. Concurrent external editing is still unsupported. Atomic replacement prevents partial files during a normal write failure but does not resolve simultaneous edits.

When expanding the supported subset, update parsing and writing in [Uiipc](../../src/uiipc.ml), GUI parsing and preference generation, and tests for listing, comparison, explicit save and automatic save. The [test guide](../TESTING.md) links to the suites.
