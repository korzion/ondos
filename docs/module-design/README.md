# Ondos Module Design Document

`Ondos Module Design.md` is revision 2 (13 December 2026); its first section lists the changes since the version submitted to the instructor on 9 November 2026 (CSE396 Group 2). This is the design the code follows.

| File | What |
| --- | --- |
| `CSE396 Group 2 - Ondos Module Design Document.pdf` | The version submitted on 9 November 2026 |
| `Ondos Module Design.md` | Source of the document, revision 2 (edit this, never the DOCX/PDF) |
| `ondos-diagrams/` | Figures used by the document |
| `diagrams-src/` | Mermaid sources of the figures |
| `build/` | Markdown → DOCX → PDF build |

## Build

Needs Python 3, pandoc and LibreOffice.

```
python build/lint.py "Ondos Module Design.md"
python build/build.py "Ondos Module Design.md" <workdir> <outdir>
```

Run `lint.py` first; its 16 known findings are false positives.

## Figures

Render a figure from its Mermaid source with mermaid-cli 11.17.1 (needs Node.js), run in this folder:

```
npx -y @mermaid-js/mermaid-cli@11.17.1 -i diagrams-src/<figure>.mmd -o ondos-diagrams/<figure>.png -w 1200 -s 2 -b white
```

Other versions give a different layout (12.x: square edges, shadows, narrower text).
