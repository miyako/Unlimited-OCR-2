# Unlimited-OCR feature site

The product site for Unlimited-OCR, published to GitHub Pages at
<https://miyako.github.io/Unlimited-OCR/>. The repository's workflow contract
allows exactly four Actions workflows, so the site deploys from the `gh-pages`
branch instead: run `npm run build` in `site/`, then push `site/dist/` to
`gh-pages` (Pages source is configured as that branch, root).

## Stack

Astro + Starlight, static output, modeled on the `4d-plugin-4D-Chart` site.
Markdown-first: the repository's own docs are synced into the site on every
build by `scripts/sync-content.mjs`, so the site never drifts from the source.

## Layout

| Path | What |
|---|---|
| `src/content/docs/` | Hand-written pages: `index.mdx` (landing), `features/*`, `download`, `docs/index` |
| `src/components/` | Hero, downloads, icons, footer |
| `src/styles/theme.css` | Colours (both modes), layout of the landing and feature components |
| `src/assets/art/` | Decorative AI-generated art, with `MANIFEST.json` (model and prompt of each image) |
| `scripts/sync-content.mjs` | Copies the repository's docs into the site before each build |
| `scripts/check-links.mjs` | Fails the build on a broken internal link or a missing image |

## Content pulled from the repository

`npm run build` and `npm run dev` first run `scripts/sync-content.mjs`, which copies:

- `component/Unlimited-OCR/Documentation/Classes/*.md` → `docs/classes/*`
- `MODELS.md` → `docs/models.md`
- `DESIGN.md` → `docs/design.md`

Set `UOCR_REPO=/path/to/checkout` to sync from another working copy. Sources that
do not exist yet get placeholder pages; `src/generated/site.json` records what
is available so the sidebar only shows real content. Relative links inside synced
documents are rewritten to site pages when possible, GitHub otherwise.

Synced output is git-ignored — edit the repository Markdown, never the copies.

## Building locally

```sh
cd site
npm ci
npm run build      # sync + astro build + link check
npm run dev        # sync + dev server
npm run preview    # serve dist/
```

`SITE_BASE=/Unlimited-OCR` is the default base path; the Pages workflow passes
the values reported by `actions/configure-pages`.

## Publishing

The repository's workflow contract (`scripts/workflow_contract.py`) pins exactly
four workflows — `ci.yml`, `bump-version.yml`, `build.yml` and the
`windows-signing.yml` canary — so there is no in-repo Pages workflow. Deploy
manually instead:

```sh
cd site && npm ci && npm run build
# then either:
#   - Settings -> Pages -> Source: "Deploy from a branch" on a gh-pages branch, or
#   - upload site/dist with `gh-pages`/`actions/deploy-pages` from your own fork/CI.
```

`SITE_BASE` defaults to `/Unlimited-OCR`; override `SITE_ORIGIN`/`SITE_BASE` when
serving from another host.
