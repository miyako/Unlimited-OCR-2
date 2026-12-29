// Feature site for Unlimited-OCR-2: Astro + Starlight, static output for GitHub Pages.
// scripts/sync-content.mjs runs first (npm run build / dev) and writes src/generated/site.json,
// which says which documentation exists; the sidebar shows only what is there.
import fs from 'node:fs';
import { defineConfig } from 'astro/config';
import starlight from '@astrojs/starlight';

const data = JSON.parse(fs.readFileSync(new URL('./src/generated/site.json', import.meta.url), 'utf8'));
const has = data.available;
const grammar = JSON.parse(fs.readFileSync(new URL('./src/grammars/4d.json', import.meta.url), 'utf8'));

// GitHub Pages serves a project site under /<repository>/. The Pages workflow passes the
// values actions/configure-pages reports; these defaults match them.
const site = process.env.SITE_ORIGIN || 'https://miyako.github.io';
const base = process.env.SITE_BASE || '/Unlimited-OCR-2';

const docs = [{ label: 'Documentation home', slug: 'docs' }];
if (has.classes) docs.push({ label: 'Classes', collapsed: true, items: [{ autogenerate: { directory: 'docs/classes' } }] });
if (has.models) docs.push({ label: 'Models', slug: 'docs/models' });
if (has.design) docs.push({ label: 'Design document', slug: 'docs/design' });

export default defineConfig({
  site,
  base,
  trailingSlash: 'always',
  integrations: [
    starlight({
      title: 'Unlimited OCR 2',
      description:
        'Offline document OCR for 4D and the command line: the unlimitedocr2 CLI and the Unlimited-OCR-2 component, with Unlimited-OCR v1 and v2 models, single-page and multi-page parsing, and structured markdown output.',
      logo: { src: './src/assets/logo.svg', alt: '' },
      favicon: '/favicon.svg',
      social: [{ icon: 'github', label: 'GitHub', href: data.github }],
      editLink: { baseUrl: `${data.github}/edit/main/site/` },
      lastUpdated: false,
      customCss: ['./src/styles/theme.css'],
      components: { Footer: './src/components/Footer.astro', Hero: './src/components/Hero.astro' },
      expressiveCode: {
        shiki: { langs: [grammar] },
        themes: ['github-dark-default', 'github-light-default'],
        styleOverrides: { borderRadius: '0.6rem', codeFontSize: '0.85rem' },
        defaultProps: { wrap: true },
      },
      head: [
        { tag: 'meta', attrs: { property: 'og:image', content: `${site}${base}/og.jpg` } },
        { tag: 'meta', attrs: { name: 'twitter:card', content: 'summary_large_image' } },
      ],
      sidebar: [
        {
          label: 'Product',
          items: [
            { label: 'Overview', link: '/' },
            { label: 'The CLI', slug: 'features/cli' },
            { label: 'The 4D component', slug: 'features/component' },
            { label: 'Models and formats', slug: 'features/models' },
            { label: 'Download', slug: 'download' },
          ],
        },
        { label: 'Docs', items: docs },
      ],
    }),
  ],
});
