// Pulls the repository's documentation into the site before every build:
//
//   component/Unlimited-OCR-2/Documentation/Classes/*.md
//                              -> src/content/docs/docs/classes/*
//   MODELS.md                  -> src/content/docs/docs/models.md
//   DESIGN.md                  -> src/content/docs/docs/design.md
//
// A source that does not exist yet gets a placeholder page, and
// src/generated/site.json records what is available, so the navigation shows only
// what is there. Everything written here is ignored by Git (site/.gitignore).
//
// Markdown is copied as is, except: a title is taken from the first "# Heading" when there is no
// frontmatter title (and that heading is removed, as Starlight prints the title), README.md
// becomes the section's index page, and relative links are rewritten: to the site page for a
// document the site carries, and to GitHub for anything else in the repository.

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const site = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
// UOCR_REPO: read the documentation from another checkout (used to test the site with content).
const repo = path.resolve(process.env.UOCR_REPO || path.resolve(site, '..'));
const content = path.join(site, 'src/content/docs');
const generated = path.join(site, 'src/generated');
const publicDocs = path.join(site, 'public/docs');
export const GITHUB = 'https://github.com/miyako/Unlimited-OCR-2';

const rel = (p) => path.relative(repo, p).split(path.sep).join('/');
const exists = (p) => fs.existsSync(p);
const isDir = (p) => exists(p) && fs.statSync(p).isDirectory();

function walk(dir) {
  const out = [];
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    if (entry.name.startsWith('.')) continue;
    const full = path.join(dir, entry.name);
    if (entry.isDirectory()) out.push(...walk(full));
    else out.push(full);
  }
  return out;
}

// Starlight's default ids: the path without extension, slugified per segment.
function slugSegment(s) {
  return s
    .normalize('NFKD')
    .toLowerCase()
    .replace(/[^\p{L}\p{N}\s_-]/gu, '')
    .trim()
    .replace(/\s+/g, '-');
}
function pageId(destRel) {
  const noExt = destRel.replace(/\.(md|mdx)$/i, '');
  const segs = noExt.split('/').map(slugSegment);
  if (segs[segs.length - 1] === 'index') segs.pop();
  return segs.join('/');
}

// ---------------------------------------------------------------------------------------------
// Sources

const sections = [
  { key: 'classes', title: 'Classes', from: 'component/Unlimited-OCR-2/Documentation/Classes', to: 'docs/classes' },
];
const singles = [
  { key: 'models', from: 'MODELS.md', to: 'docs/models.md', order: 1 },
  { key: 'design', from: 'DESIGN.md', to: 'docs/design.md', order: 90 },
];

// Output folders owned by this script (cleaned on every run).
const owned = ['docs/classes', 'docs/models.md', 'docs/design.md'];
for (const o of owned) fs.rmSync(path.join(content, o), { recursive: true, force: true });
fs.rmSync(publicDocs, { recursive: true, force: true });
fs.mkdirSync(generated, { recursive: true });

// Every file to copy: [absolute source, destination relative to src/content/docs, extra frontmatter]
const files = [];
const available = {};

for (const s of sections) {
  const src = path.join(repo, s.from);
  const md = isDir(src) ? walk(src).filter((f) => /\.md$/i.test(f)) : [];
  available[s.key] = md.length > 0;
  if (!available[s.key]) continue;
  const hasIndex = md.some((f) => /^(readme|index)\.md$/i.test(path.relative(src, f)));
  for (const f of md) {
    let r = path.relative(src, f).split(path.sep).join('/');
    if (/(^|\/)readme\.md$/i.test(r)) r = r.replace(/readme\.md$/i, 'index.md');
    // Astro treats "_"-prefixed files as private and never renders them; the class docs use
    // "_CLI"/"_Process" for implementation-detail classes, so publish them under plain names.
    r = r.replace(/(^|\/)_+/, '$1');
    files.push([f, `${s.to}/${r}`, {}]);
  }
  if (!hasIndex) available[`${s.key}NoIndex`] = true;
}
for (const s of singles) {
  const src = path.join(repo, s.from);
  available[s.key] = exists(src);
  if (available[s.key]) files.push([src, s.to, { sidebar: { order: s.order } }]);
}

// Map of repository path -> site page id, for link rewriting.
const pageOf = new Map();
for (const [src, dest] of files) if (/\.md$/i.test(src)) pageOf.set(rel(src), pageId(dest));

// ---------------------------------------------------------------------------------------------
// Markdown transform

function splitFrontmatter(text) {
  const m = /^---\r?\n([\s\S]*?)\r?\n---\r?\n?/.exec(text);
  return m ? { fm: m[1], body: text.slice(m[0].length) } : { fm: null, body: text };
}

const yamlString = (s) => JSON.stringify(s);

// embed: an image shown in the page (![]() or <img>), which Astro processes from the copied
// file; any other link to a non-Markdown file is served from public/ at the same path.
function rewriteTarget(target, srcFile, fromId, embed = false) {
  if (/^([a-z][a-z0-9+.-]*:|#|\/\/)/i.test(target)) return target; // absolute URL, anchor
  const [pathPart, hash = ''] = target.split('#');
  const clean = decodeURI(pathPart.split('?')[0]);
  if (!clean) return target;
  const resolved = clean.startsWith('/')
    ? path.join(repo, clean)
    : path.resolve(path.dirname(srcFile), clean);
  const r = rel(resolved);
  if (r.startsWith('..')) return target;
  const anchor = hash ? `#${hash}` : '';
  if (pageOf.has(r)) {
    // A relative URL between pages: works under any base path.
    const fromDir = `/${fromId}/`.replace(/\/+$/, '/');
    const toDir = `/${pageOf.get(r)}/`.replace(/\/+/g, '/');
    let u = path.posix.relative(fromDir, toDir);
    u = u ? `${u}/` : './';
    return u + anchor;
  }
  const copied = files.find(([s]) => s === resolved);
  if (copied && !/\.md$/i.test(resolved)) {
    if (embed) return target;  // relative to the copied Markdown file
    const out = path.join(publicDocs, ...copied[1].replace(/^docs\//, '').split('/'));
    fs.mkdirSync(path.dirname(out), { recursive: true });
    fs.copyFileSync(resolved, out);
    const fromDir = `/${fromId}/`.replace(/\/+/g, '/');
    return path.posix.relative(fromDir, `/${copied[1]}`) + anchor;
  }
  const kind = isDir(resolved) ? 'tree' : 'blob';
  return `${GITHUB}/${kind}/main/${r}${anchor}`;
}

function rewriteLinks(body, srcFile, fromId) {
  let inFence = false;
  return body
    .split('\n')
    .map((line) => {
      if (/^\s*(```|~~~)/.test(line)) inFence = !inFence;
      if (inFence) return line;
      return line
        .replace(/(!?\[[^\]]*\]\()(<[^>]+>|[^)\s]+)((?:\s+"[^"]*")?\))/g, (m, a, t, b) => {
          const bare = t.startsWith('<') ? t.slice(1, -1) : t;
          return a + rewriteTarget(bare, srcFile, fromId, a.startsWith('!')) + b;
        })
        .replace(/^(\s*\[[^\]]+\]:\s*)(\S+)/, (m, a, t) => a + rewriteTarget(t, srcFile, fromId))
        .replace(/(<(img|a)\b[^>]*?\s(?:src|href)=")([^"]+)(")/g, (m, a, tag, t, b) => a + rewriteTarget(t, srcFile, fromId, tag === 'img') + b);
    })
    .join('\n');
}

function transform(srcFile, dest, extra) {
  const text = fs.readFileSync(srcFile, 'utf8');
  let { fm, body } = splitFrontmatter(text);
  const lines = fm ? fm.split('\n') : [];
  if (!lines.some((l) => /^title\s*:/.test(l))) {
    const h1 = /^#[ \t]+(.+?)[ \t]*#*[ \t]*$/m.exec(body);
    let title = h1 ? h1[1] : path.basename(srcFile, '.md').replace(/\.md$/i, '').replace(/^\d+[-_ ]*/, '').replace(/[-_]/g, ' ');
    if (h1) body = body.slice(0, h1.index) + body.slice(h1.index + h1[0].length).replace(/^\s*\n/, '');
    lines.unshift(`title: ${yamlString(title.replace(/`/g, ''))}`);
  }
  if (extra.sidebar && !lines.some((l) => /^sidebar\s*:/.test(l))) {
    lines.push(`sidebar:\n  order: ${extra.sidebar.order}`);
  }
  if (!lines.some((l) => /^sidebar\s*:/.test(l)) && /(^|\/)index\.md$/.test(dest)) {
    lines.push(`sidebar:\n  order: 0\n  label: Overview`);  // a folder's landing page comes first
  }
  if (!lines.some((l) => /^sidebar\s*:/.test(l))) {
    const m = /^(\d+)[-_ ]/.exec(path.basename(srcFile));
    lines.push(`sidebar:\n  order: ${(extra.offset ?? 0) + (m ? Number(m[1]) : 50)}`);
  }
  lines.push(`editUrl: ${yamlString(`${GITHUB}/edit/main/${rel(srcFile)}`)}`);
  body = rewriteLinks(body, srcFile, pageId(dest));
  return `---\n${lines.join('\n')}\n---\n\n${body}`;
}

// ---------------------------------------------------------------------------------------------
// Write

let count = 0;
for (const [src, dest, extra] of files) {
  const out = path.join(content, dest);
  fs.mkdirSync(path.dirname(out), { recursive: true });
  if (/\.md$/i.test(src)) fs.writeFileSync(out, transform(src, dest, extra));
  else fs.copyFileSync(src, out);
  count++;
}

function placeholder(dest, title, body) {
  const out = path.join(content, dest);
  fs.mkdirSync(path.dirname(out), { recursive: true });
  fs.writeFileSync(out, `---\ntitle: ${yamlString(title)}\nsidebar:\n  order: 0\n  label: Overview\neditUrl: false\npagefind: false\n---\n\n${body}\n`);
}

for (const s of sections) {
  if (!available[s.key]) {
    placeholder(`${s.to}/index.md`, s.title,
      `:::note[In preparation]\nThe ${s.title.toLowerCase()} is being written. It will appear here, generated from ` +
      `[\`${s.from}/\`](${GITHUB}/tree/main/${s.from}) in the repository, once it is merged.\n:::`);
  } else if (available[`${s.key}NoIndex`]) {
    const pages = files.filter(([src, d]) => d.startsWith(`${s.to}/`) && /\.md$/i.test(src));
    const links = pages
      .map(([src, d]) => `- [${transform(src, d, {}).match(/^title: (.*)$/m)[1].replace(/^"|"$/g, '')}](./${pageId(d).slice(s.to.length + 1)}/)`)
      .join('\n');
    placeholder(`${s.to}/index.md`, s.title, links);
  }
}

const template = JSON.parse(fs.readFileSync(path.join(repo, 'template.json'), 'utf8'));
const version = template.version;

// The download buttons link to the latest *published* release, which can be behind the
// repository's version (bumped before the release is built). Without network access they fall
// back to releases/latest, which GitHub redirects to that same release.
async function latestRelease() {
  try {
    const headers = { Accept: 'application/vnd.github+json', 'User-Agent': 'unlimited-ocr-site-build' };
    if (process.env.GITHUB_TOKEN) headers.Authorization = `Bearer ${process.env.GITHUB_TOKEN}`;
    const api = GITHUB.replace('https://github.com/', 'https://api.github.com/repos/');
    const r = await fetch(`${api}/releases/latest`, { headers, signal: AbortSignal.timeout(10000) });
    if (!r.ok) return null;
    const j = await r.json();
    return { tag: j.tag_name, version: String(j.tag_name).replace(/^v/, ''), url: j.html_url };
  } catch {
    return null;
  }
}
const published = await latestRelease();
const data = {
  version,
  github: GITHUB,
  // version: the repository's version; releaseVersion: the latest published release (null when
  // unknown); release: where the download buttons go.
  releaseVersion: published?.version ?? null,
  release: published?.url ?? `${GITHUB}/releases/latest`,
  available,
};
fs.writeFileSync(path.join(generated, 'site.json'), JSON.stringify(data, null, 2) + '\n');

const flags = Object.entries(available)
  .filter(([k]) => !k.endsWith('NoIndex'))
  .map(([k, v]) => `${k} ${v ? 'yes' : 'no'}`)
  .join(', ');
console.log(`sync-content: ${count} files; ${flags}; version ${version}, latest release ${published?.tag ?? 'unknown'}`);
