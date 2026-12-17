# Handoff: the Exact port of MarkLens, continued on macOS

Written for Claude Code on macOS, picking up from a Windows session on
2026-12-15, continued on a Mac on 2026-12-16, and re-tested on Windows with a
rebuilt Exact the same evening.

**The port is parked.** It has two blockers, and both are in Exact rather than
in this code: the file pickers no host admits, and a data module shape whose
documentation and compiler disagree. The second looks fatal to the design as
written - see "What the Mac session found". The decision was to wait until
Exact is further along. Everything below is kept so that whoever picks this up
does not repeat the afternoon.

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
| `exact check macos --strict` | three findings: the two pickers, and `app.ts` fails its type check. See below |
| iOS, Android | same picker refusal |
| `input type="file"` | passes the macOS, iOS and Android checks (tested in a five-line app) |
| Windows runner | no file dialogs, text fields or data modules; a dead end |
| `exact setup --check` (Mac) | web, iOS and **macOS ready** (`local-xcode`); Linux and Android unavailable, as expected on this machine |

Still unverified, and now unreachable behind the blockers:
- whether `doc:/` reads, `watch` and `recentDocuments` behave as
  `storage.d.ts` says;
- how Markdown links in a `markup="markdown"` text reach the app on native
  hosts. The view routes them through `main … navigate=follow`, which is a
  guess based on `contract/corpus/routes.contract`.

## What the Mac session found

Exact 0.1.0, macOS 27.2, Apple Silicon, Xcode 27.2.

**The toolchain works.** `exact setup --check` reports macOS ready, and
`exact check` with no host passes. The TypeScript tools that Windows never had
install with the commands in the checkout's own RFC
(`llp/1252-native-macos-appkit-host.rfc.md:975`):

```sh
root="${XDG_CACHE_HOME:-$HOME/.cache}/exact/ts-tools/esbuild-0.28.2-tsc-7.0.2"
npm install --prefix "$root" --ignore-scripts --no-audit --no-fund --save-exact \
  @esbuild/darwin-arm64@0.28.2 @typescript/typescript-darwin-arm64@7.0.2
cp -R "$root/node_modules/@esbuild/darwin-arm64/bin" "$root/bin"
cp -R "$root/node_modules/@typescript/typescript-darwin-arm64/lib" "$root/lib"
```

`js/ts-build/src/lib.rs:67` resolves `bin/esbuild` and then the first of
`lib/tsc`, `node_modules/@typescript/typescript-darwin-arm64/lib/tsc` or
`bin/tsc`, so that layout is what it wants. With them present, `app.ts` is
type-checked for the first time.

**Blocker 1: the pickers, as expected.** `macos host does not admit
`command.showOpenFilePicker`` and the same for `showDirectoryPicker`, at
`app.contract:85` and `:87`. Unchanged from what the Windows session read.

**Blocker 2: the data module shape, which is new.** `app.ts` is written as a
`const sources: Sources` object plus

```ts
export const answer: Answer = (source, args, store, storage, native) =>
  sources[source](args, store, storage, native);
```

That is not a guess. It is copied from Exact's own recipe,
`contract/reference/docs/recipes/files-and-grants.md:52-61`, and it is the
shape of Exact's own test apps (`contract/cli/tests/tide/app/app.ts`,
`.../bell/app/app.ts`) and of its docs site (`docs/site/app.ts:322,373`).

The generated declarations ask for something else:

```ts
export type Sources = { [S in Source]: (...args: Args<S>) => Result<S> | Promise<Result<S>> };
export type Answer  = <S extends Source>(source: S, ...args: Args<S>) => …
```

Arguments spread, and **no `store` or `storage` parameters**. The compiler is
concrete about it: `loadDocument` must be `(args_0: string) => …`, and the
error is `Target signature provides too few arguments. Expected 3 or more, but
got 1.`

That matters more than a signature mismatch, because `data/storage.d.ts`
opens:

> Storage capabilities supplied by the host. Import these types; there are no
> ambient fs/sqlite globals and importing a type conveys no authority.

If a source cannot be handed `storage` and there is no global, a source cannot
read a file - which is the whole of this port.

**What could not be settled.** No app in the checkout serves as a control.
`host/tui-stub/examples/tui-video` is the only one using the top-level-export
shape the compiler asks for, and it never touches storage; the three
dispatcher-shape apps all fail their own checks earlier, on a missing
`@fixture/tide` package and missing `docs/site/content/*.json`. So neither
shape was seen compiling *with* storage, and a manifest key or flag that
reconciles the two cannot be ruled out. `app.contract.d.ts` is generated into
a temporary directory during the check and never written beside the app, so
reading the real `Source`, `Args` and `Result` for this app needs the
compiler, not the filesystem.

## Re-tested on Windows, 2026-12-16

Exact rebuilt from its checkout at `0532c59546` ("Keep the UIKit reading
position when navigation bars change"), which follows "Keep Windows form
controls reachable at large text sizes (#5420)". It still reports 0.1.0. Both
blockers stand.

**Blocker 2 is now readable rather than inferred.**
`contract types app.contract -o app.d.ts` (with `EXACT_ROOT` set) writes the
generated declarations to a file, which the Mac session could not get at. They
say what the type check said:

```ts
export type Sources = { [S in Source]: (...args: Args<S>) => Result<S> | Promise<Result<S>> };
```

There is no `store` or `storage` parameter, and no global that offers storage:
the three `declare global` blocks hold `fetch`, sign-in, canvas capture and
network listeners. One new detail: agent tool handlers do get storage,
`(args: SchemaInput<S>, store: Store, storage: Storage) => unknown`, so storage
reaches some code in a data module, just not a source.

**Blocker 1 moved on one host.** The new **Linux** host
(`exact check linux --strict`) does not refuse `showOpenFilePicker` or
`showDirectoryPicker`; its only finding was the TypeScript tools this machine
lacks. macOS still refuses both. iOS and Android were not re-checked.

**Windows itself cannot run this app.** The host's README
(`../exact/host/windows/README.md`, "Preview limits") says "Images,
application functions, HTTP, host commands, native modules and explicit link
targets remain outside the preview" - no data module, no pickers, no
`scrollIntoView`, in either Windows build. One-element probe apps through
`exact-windows`:

| Probe | Result |
|---|---|
| rows, columns, buttons, scroll, opacity, checkbox-role buttons | opens |
| `text … markup="markdown"` | opens (new) |
| `routes` with `main` navigation | refused: "Windows preview cannot display Image" |
| any `resource` | refused: "Windows preview has no application function for load" |
| any `input` | refused: "Windows text services are unavailable" (`host/windows/src/lib.rs:138`) |

Routes and text fields need the other build, `exact-windows-form` with its
`apps` feature, which was not installed. `exact dev`, `exact check` and
sessions (`exact open`, `show`) still have no Windows host, and
`exact build windows` still reports no packager.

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

Steps 1 and 2 are **done**; see "What the Mac session found". Step 3 onwards
is blocked, and step 3 alone would not unblock it - blocker 2 sits underneath
the pickers and would survive any amount of work on them.

Before resuming, check whether either blocker has moved:

```sh
cd exact && exact check macos --strict
```

Two findings instead of three means the data module shape is settled and step
3 is worth starting. Zero means both are, and the plan below runs as written.

Blocker 2 can also be read directly, on any machine and without the TypeScript
tools: `contract types app.contract -o app.d.ts`, then look at `Sources`. When
its functions take `storage` (or a global offers it), the shape has moved.

1. ~~**Environment.**~~ Done: macOS ready, TypeScript tools installed.
2. ~~**Baseline.**~~ Done: two picker refusals plus the `app.ts` type check.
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

Two things, and the second is the one that stopped the port.

**The pickers.** No app in `../exact/apps` uses a file picker. On the native
hosts no route lets a viewer open an arbitrary document by path. On Windows,
the trial runner's `input type="file"` draws a box and opens nothing; whether
macOS behaves the same was never reached, because blocker 2 comes first.

**The recipe and the compiler disagree about a data module.**
`contract/reference/docs/recipes/files-and-grants.md:52-61` documents
`(args, store, storage)` handlers behind an `answer` dispatcher, and the
generated `Sources` and `Answer` types admit neither the dispatcher nor the
`store` and `storage` parameters. Since `data/storage.d.ts` rules out ambient
globals, following the recipe is the only documented way for a source to read
a file, and it does not compile. A reproduction is about ten lines, or this
app as it stands.

Both were found with Exact 0.1.0 on macOS 27.2.
