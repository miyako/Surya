// Copies the repository's documents into the site before every build, so they are
// written once. The first heading becomes the page title, links between documents become site
// links, and links to anything else in the repository go to GitHub.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const site = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const repo = path.resolve(site, '..');
const base = (process.env.SITE_BASE || '/Surya').replace(/\/$/, '');
const github = 'https://github.com/miyako/Surya/blob/main/';
const pages = {
  'component/Surya/Documentation/Classes/Surya.md': ['api', 'API reference', 'Every method, option and result of the Surya class.'],
  'docs/models.md': ['models', '', 'Installing the model, and what its license allows.'],
  'docs/protocol.md': ['protocol', '', 'The command line, JSON lines and HTTP interfaces.'],
  'docs/architecture.md': ['architecture', '', 'How the component, the CLI and the model work together.'],
  'docs/build.md': ['build', '', 'Building, signing and releasing the component.'],
  'docs/testing.md': ['testing', '', 'The tests, and what has been verified where.'],
};

const out = path.join(site, 'src/content/docs/docs');
fs.rmSync(out, { recursive: true, force: true });
fs.mkdirSync(out, { recursive: true });
for (const [source, [slug, title, description]] of Object.entries(pages)) {
  let text = fs.readFileSync(path.join(repo, source), 'utf8');
  const heading = text.match(/^# (.+)\n/);
  if (!heading) throw new Error(`${source}: needs a first heading`);
  text = text.slice(heading[0].length).replace(/\]\((?!https?:|#|mailto:)([^)\s]+)\)/g, (all, link) => {
    const [file, hash] = link.split('#');
    const target = path.relative(repo, path.resolve(repo, path.dirname(source), file)).split(path.sep).join('/');
    if (!fs.existsSync(path.join(repo, target))) throw new Error(`${source}: broken link ${link}`);
    const page = pages[target];
    return `](${page ? `${base}/docs/${page[0]}/` : github + target}${hash ? `#${hash}` : ''})`;
  });
  const front = { title: title || heading[1], description, editUrl: `https://github.com/miyako/Surya/edit/main/${source}` };
  fs.writeFileSync(path.join(out, `${slug}.md`), `---\n${Object.entries(front).map(([k, v]) => `${k}: ${JSON.stringify(v)}`).join('\n')}\n---\n${text}`);
}
console.log(`sync-content: ${Object.keys(pages).length} documents`);
