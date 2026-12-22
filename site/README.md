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

The repository's workflow contract allows four workflows only, and none of them
publishes the site.
