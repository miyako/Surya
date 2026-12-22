// Feature site of Surya for 4D: Astro + Starlight, static output for GitHub Pages.
// scripts/sync-content.mjs runs first and copies the repository's documents.
import fs from 'node:fs';
import { defineConfig } from 'astro/config';
import starlight from '@astrojs/starlight';

const grammar = JSON.parse(fs.readFileSync(new URL('./src/grammars/4d.json', import.meta.url), 'utf8'));
const github = 'https://github.com/miyako/Surya';
const site = process.env.SITE_ORIGIN || 'https://miyako.github.io';
const base = process.env.SITE_BASE || '/Surya';

export default defineConfig({
  site,
  base,
  trailingSlash: 'always',
  integrations: [
    starlight({
      title: 'Surya for 4D',
      description: 'Offline OCR for 4D: text, layout, tables and formulas from images and PDFs, on macOS and Windows.',
      logo: { src: './src/assets/logo.png', alt: '' },
      favicon: '/favicon.png',
      social: [{ icon: 'github', label: 'GitHub', href: github }],
      lastUpdated: false,
      customCss: ['./src/styles/theme.css'],
      expressiveCode: {
        shiki: { langs: [grammar] },
        themes: ['github-dark-default', 'github-light-default'],
        styleOverrides: { borderRadius: '0.5rem', codeFontSize: '0.85rem' },
        defaultProps: { wrap: true },
      },
      head: [{ tag: 'meta', attrs: { property: 'og:image', content: `${site}${base}/og.png` } }],
      sidebar: [
        { label: 'Overview', link: '/' },
        { label: 'Get started', slug: 'get-started' },
        { label: 'API reference', slug: 'docs/api' },
        { label: 'Models and license', slug: 'docs/models' },
        { label: 'Protocol and CLI', slug: 'docs/protocol' },
        { label: 'Development', items: [
          { label: 'Architecture', slug: 'docs/architecture' },
          { label: 'Building and releasing', slug: 'docs/build' },
          { label: 'Tests', slug: 'docs/testing' },
        ] },
      ],
    }),
  ],
});
