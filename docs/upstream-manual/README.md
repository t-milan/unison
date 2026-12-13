# Upstream Unison 2.54.0 manual

These LaTeX sources are the manual inherited from upstream Unison. They are not
built and describe upstream behavior. Where they differ from this fork, trust
the [user guide](../USER_GUIDE.md), [migration guide](../MIGRATION.md) and
[changelog](../../CHANGELOG.md).

Upstream generated `src/strings.ml`, the text behind `unison -doc`, from this
manual with `docs.ml`. Nothing here runs that generator. The committed
`src/strings.ml` has since been edited directly, so regenerating it would
discard those edits.
