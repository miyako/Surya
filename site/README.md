# Site

The feature site of Surya for 4D, made with Astro and Starlight, for
<https://miyako.github.io/Surya/>.

```sh
npm ci
npm run dev      # http://localhost:4321/Surya/
npm run build    # writes dist/ and fails on a broken internal link
```

`src/content/docs/index.mdx` and `get-started.mdx` are written here. The other pages are
copied from `docs/` and the class documentation by `scripts/sync-content.mjs`: edit the originals.

The samples on the first page are original documents made by `scripts/make-samples.py`.
`src/data/*.json` is the unedited output of `surya-cli --input public/samples/NAME.png`.

## Publishing

GitHub Pages serves the root of the `gh-pages` branch, which holds only the built
files. The repository's workflow contract allows four workflows, and none of them
publishes the site, so it is done by hand from the repository's root:

```sh
npm --prefix site run build
touch site/dist/.nojekyll
git worktree add ../surya-pages gh-pages
rsync -a --delete --exclude .git site/dist/ ../surya-pages/
git -C ../surya-pages add -A
git -C ../surya-pages commit -m "Publish site"
git -C ../surya-pages push origin gh-pages
git worktree remove ../surya-pages
```
