# Handoff: the Exact port of MarkLens, continued on macOS

Written for Claude Code on macOS, picking up from a Windows session on
2026-12-15. Read all of it before running anything. Nothing here has been
tried on a Mac yet.

## Goal

An experiment: port MarkLens (this repo's Markdown viewer) to **Exact**, an app
framework whose UI is written in a language called **Contract**. The user chose
an Exact-native design, in their words "a simple wrapper would prove nothing":
Contract renders the Markdown itself, one `text … markup="markdown"` per block,
instead of an `iframe` around the old comrak renderer. Where Exact can't do
something MarkLens does, record that as a finding rather than working around it
silently.

The behaviour to match is `shared/spec/SPEC.md`. The Rust port (`rust/`) was the
reference.

## The user

- They have no main platform: it's whichever machine they're on. Work on the
  machine you're on and don't steer them to another.
- Give the analysis first and ask afterwards. Put the options in prose, because
  the question dialog hides the reasoning behind them.
- Deliver only what was asked. **Don't commit or push** unless they ask.

## Where things are

- `exact/` in this repo is the port:
  - `app.contract` is the view, state, routing and find bar, about 240 lines.
  - `app.ts` is the data module. It reads files, splits Markdown into blocks,
    rewrites links into app routes, and runs Find, ported from
    `shared/web/find.js` and `rust/src-tauri/src/links.rs`.
  - `app.json` is the manifest, with id `solutions.ddj.marklens.exact`.
- The Exact checkout is a sibling of this repo (`../exact` on Windows; confirm
  the path on the Mac). It has no user guide. The docs are:
  - `contract/reference/docs/recipes/*.md`, task-sized and the most useful;
  - `contract/reference/docs/contract-grammar.md`, the standard-function table
    (despite the name);
  - `contract/corpus/*.contract`, one feature per file;
  - `data/storage.d.ts`, the storage API;
  - `exact explain <diagnostic-id>`.
- The closest example app is `../exact/apps/duo-lab`. It renders Markdown
  blocks, builds menus (`button popovertarget=…` opening
  `column popover="auto" role="menu"`), and uses `image "symbol:…"` icons.
- The installed CLIs are `exact`, `contract` (needs `EXACT_ROOT` set to the
  checkout) and, on Windows, `exact-windows`. All report version 0.1.0.

## What the port does

- **Routes:** `/` is the empty state plus Recent, `/doc/:path` a document,
  `/folder/:path` a folder listing. The router is the Back stack: a link
  pushes, and opening a file from the picker resets the stack.
- **Documents:** `app.ts` splits the file where a parser would (fenced code and
  lists stay whole) and rewrites relative `.md` links to `/doc/<path>` routes.
  File paths are Exact's `doc:/<n>/<name>` handles.
- **Find:** the bar, the counter (`3 of 12`, `No matches`, `5000+`,
  `Bad pattern`), the four options (whole words disabled under a regex), and
  a results list with 40 characters of context. Choosing a hit scrolls to and
  highlights its whole block; Contract can't highlight inside a Markdown text.
- **Other features:** zoom (persisted), reload, auto-reload through
  `storage.fs.watch`, and Recent through `storage.fs.recentDocuments()` with
  the `doc.keep` grant.
- **Omitted:** export to PDF, reveal in file manager, Mermaid, code
  highlighting, the shared `settings.json`, and Escape to close Find.

## What's verified, and on what

| Check | Result |
|---|---|
| `exact check` (no host) | passes |
| `exact check web --strict` | fails. Web runs `app.ts` only at **publish time** as a pure function, so a source that reads files can't exist there. It also refused the `dispatch-by-name` shape of `app.ts`, the `data-markdown-*` attributes, and anything but a bare `text` in a Markdown loop row |
| `exact check macos --strict` | fails on `showOpenFilePicker` and `showDirectoryPicker` ("macos host does not admit"). On Windows it also couldn't check `app.ts`, because the TypeScript tools were missing |
| iOS, Android | same picker refusal |
| `input type="file"` | passes the macOS, iOS and Android checks (tested in a five-line app) |
| Windows runner | no file dialogs, text fields or data modules; a dead end |

Unverified anywhere:
- whether `app.ts`'s `answer(source, args, store, storage, native)` export
  works on macOS;
- whether `doc:/` reads, `watch` and `recentDocuments` behave as
  `storage.d.ts` says;
- how Markdown links in a `markup="markdown"` text reach the app on native
  hosts. The view routes them through `main … navigate=follow`, which is a
  guess based on `contract/corpus/routes.contract`.

## Contract lessons from the first session

- Indentation-based. Nodes are written `name attr=value`, events bind to
  actions (`press=open`, `change=gotFile`), and expressions look like
  TypeScript.
- Inside an action, reads see the state from **before** the action. To use a
  new value, bind it with `let` first (`analyze-read-after-assign`).
- `font-weight=600` takes no quotes. Widths are in `rem` (`max-width="56rem"`).
  Colours must be roles (`-exact-secondary-label`, `-exact-separator`,
  `-exact-fill`) or `light-dark(a, b)`.
- `exact check <host> --strict` is the admission check for each host. Run it
  for macOS before anything else.
- The `contract` CLI needs `EXACT_ROOT`. Building a plan is
  `contract build app.contract --target <host> -o app.plan`.
- Checking or building `app.ts` needs the TypeScript tools: esbuild 0.28.2 and
  tsc 7.0.2 under `~/.cache/exact/ts-tools/esbuild-0.28.2-tsc-7.0.2`, or
  `EXACT_TS_TOOLS_DIR`, plus `exact-ts-build`, a crate at
  `../exact/js/ts-build`. They weren't installed on Windows; check whether
  they are on the Mac.

## Plan on macOS

Report what each step shows before moving to the next. Each one is a finding
in itself.

1. **Environment.** Run `exact setup --check`; macOS should report ready
   (it needs Apple Silicon and Xcode). Check for the TypeScript tools.
2. **Baseline.** From `exact/`, run `exact check` and then
   `exact check macos --strict`. Expect the two picker refusals. Note anything
   new, especially what `app.ts` gets refused for once the TypeScript tools
   are present.
3. **Replace the pickers.** Swap `showOpenFilePicker` and `showDirectoryPicker`
   for an `input type="file"` with a `change` handler that takes `Picked[]`.
   Find `Picked`'s fields from the compiler or
   `../exact/plan/tables/format.json`. The documented example
   (`contract/reference/docs/reference.md`) suggests a pick lands as a copy
   under `app:/tmp`, which would need an `fs.read app:/tmp` grant. A copy has
   no folder and never changes, so relative links and auto-reload probably
   break; that's a finding, not a bug to hide. There may be no folder input;
   say so if so.
4. **Run it.** `exact dev macos` stamps and launches the native AppKit host.
   Ask the user to open `shared/spec/sample/` documents and report what
   renders: headings, lists, tables, code, images (probably not) and links.
5. **Drive it without the window.** `exact open /`, `exact show`,
   `exact requests` and `exact answer` run a session that reads the screen as
   text. Use them to check Find and navigation without asking the user to
   click.
6. **Optional:** add an `app.test.contract` (see
   `recipes/persisted-setting.md` and `recipes/keyboard-and-focus.md` for the
   syntax) and run `exact test`.

## Easy wins once it runs

- Toolbar icons: replace the text labels with `image "symbol:…"`, as duo-lab
  does.
- The spec's path menu on the document name, and Open Recent, using duo-lab's
  menu pattern.
- `link href=…` for links, if Markdown links don't reach the app.
- Escape closing the find bar.

## Worth reporting to Exact

No app in `../exact/apps` uses a file picker. On the native hosts no route
lets a viewer open an arbitrary document by path. On Windows, the trial
runner's `input type="file"` draws a box and opens nothing. If macOS behaves
the same, the user may want an issue filed with a minimal reproduction.
