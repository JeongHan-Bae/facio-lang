# Contributing to FacIO

## Commits

Write commit messages in English. Use one behavior and one or more specific domains in the subject, separating multiple domains with commas. Follow the subject with a blank line and, when useful, a brief explanation. Then describe zero or more affected modules in their own sections. Add optional sections such as Docs or Tests after the module sections when they clarify the change. Use plain text and `*` for body bullets; do not nest lists or use Markdown formatting in the commit body.

Keep each explanation paragraph and each `*` entry on one source line. Leave blank lines between sections and paragraphs; do not manually wrap commit-message prose.

```text
<behavior>(<domain>[, <domain>...]): <short description>

<optional brief explanation>

<optional module sections, zero or more>:
* <module-specific changes>

<optional cross-module sections, zero or more>:
* <changes or verification>
```

For example:

```text
feat(compiler, runtime): add structured input snapshots

This change makes a complete host input version visible at defined execution boundaries.

Compiler:
* Emit input bindings in the Program Image.

Runtime:
* Latch a complete input version when execution resumes.

Tests:
* Compare Native and WASM snapshots at publication and resume boundaries.
```

The body may be omitted when the subject fully explains the change. Name the behavior and actual domain; avoid generic subjects such as `fix: fix a bug`.
