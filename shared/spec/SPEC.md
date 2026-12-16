# Marklens — behavior spec (shared across all ports)

A fast, native Markdown **viewer** (not an editor). Open a `.md`, see it rendered
with syntax highlighting and Mermaid diagrams. This spec is the contract every
port (Python/PySide6, C++/Qt, Rust/Tauri) must satisfy. The JSON fixtures beside
it are executable: each port loads them into its own test harness.

## Not in scope for the ports

Everything that existed in the macOS/iOS original *only* to fight the App
Sandbox is deleted here, because Windows/Linux desktop apps aren't sandboxed:

- No security-scoped bookmarks, no folder-grant flow, no "allow this folder" UI.
- No custom `marklens-doc:` URL scheme. The page's base URL is set to the
  document's own folder (`file://…/`), so relative images and links resolve
  natively — the exact thing the sandbox forbade.

## Rendering

1. Markdown → HTML via a CommonMark + GFM engine (tables, task lists,
   strikethrough, autolinks, fenced code).
2. A fenced code block tagged `mermaid` is rewritten from
   `<pre><code class="language-mermaid">…</code></pre>` to
   `<div class="mermaid">…</div>` (unescaped), so mermaid.js renders it.
3. The body is wrapped in the shared HTML shell (`shared/web/`): `styles.css`,
   `highlight.min.js`, `mermaid.min.js`, and a light/dark hljs theme.
4. `highlight.js` highlights `pre code` on load; mermaid runs on `.mermaid`.

## Images

The page's base URL is the document's own folder, so `![](diagram.png)`
resolves beside the file. What decodes it is the webview, not the port — which
is why the supported formats are a spec matter at all. The three ports embed
three different engines, and each engine carries its own decoders.

A source is a URL, not a filename, so it is resolved exactly as a link is -
percent-decoded, joined to the document's folder, `..` collapsed - and that
applies equally to Markdown images and to raw `<img>` tags. The decoding matters
more for images than for links, because exported screenshots put spaces in
their filenames: `iPad%20Landscape.png` names `iPad Landscape.png`, and a `%`
that does not begin an escape, as in `100%.png`, is a literal character.

The Qt ports get this from the webview, which resolves `src` against the base
URL and decodes on the way. The Rust port cannot load `file://` from its webview
and rewrites image sources to the asset protocol itself, so it resolves them
with the same function it uses for links - the one `link_cases.json` tests -
rather than a second implementation of its own. It once had a second one, which
skipped the decoding.

Every port, on every platform, renders:

`PNG`, `JPEG`, `GIF`, `WebP`, `BMP`, `ICO`, `SVG`

That list is the contract. It is deliberately a list of what works rather than
a list of what does not, because the set that does not work is open-ended and
changes with each engine and each platform. Anything absent from it is
unsupported; a document that needs one of those formats should carry a
converted copy.

A port may happen to render more, and that is not a promise. A macOS build
displays TIFF, HEIC and whatever else the system decoder knows, because
WKWebView hands decoding to ImageIO and inherits the operating system's list.
A document relying on that is relying on a platform rather than on Marklens.
Nothing joins the required set until all three ports render it on all three
platforms.

This is a deliberate divergence from the macOS original, which has no format
list of its own: it passes the HTML to WKWebView and inherits ImageIO's, so it
shows formats these ports cannot. The ports that embed Chromium — Qt WebEngine
for the C++ and Python ports everywhere, WebView2 for Rust on Windows — and
WebKitGTK for Rust on Linux all ship a smaller, web-oriented set instead.
Closing the gap would mean enumerating every format ImageIO decodes and
shipping a converter in three languages, for formats a Markdown document
almost never carries.

The seven were measured, not assumed: the same document rendered through
Chromium and through WebKitGTK, the two narrowest engines in use. Both decode
all seven; neither decodes TIFF.

## Links (intercepted, not followed by the webview)

- **External** (`https:`, `mailto:`, …) → open in the system browser.
- **In-page anchor** (`#heading`) → let the webview scroll natively.
- **Relative to another document** (`OTHER.md`, `../notes/X.md`) → open that
  file in the viewer. Fragment is dropped (no cross-file deep-link yet).
- Resolution is relative to the **document's folder**, and must handle `../`
  traversal, percent-encoded and raw spaces, and bare-fragment / empty hrefs
  (which resolve to nothing).

## Behavior

- **Reload**: re-read the file on demand; **auto-reload** when it changes on
  disk (a cross-platform file watcher). Atomic saves (write-temp-then-rename)
  must be tracked, not just in-place writes.
- **Find** in page, **zoom** in/out/reset, **export to PDF**, **reveal in the
  system file manager**.

## Launch with no document

Started with no file named on the command line, every port reopens the document
it last had open: the newest entry in the recent list that still exists. The
list is walked rather than trusting its head, because entries outlive the files
they name - renamed, deleted, or on a volume that is not mounted.

macOS complicates this, because a document opened from Finder also arrives with
nothing on the command line. The path comes later, as an Apple Event, once the
event loop is running. Reopening at once would show the previous document first
and push it back to the top of the recent list, so the reopen is deferred
briefly and stands down if a document turns up in the meantime.

## Opening a second document

One document, one process. Opening a `.md` while a document is already showing
starts another copy of the application rather than replacing what is on screen:
the two are unrelated, and replacing in place would put a file you never
navigated to on the Back stack, where Back means "the page I came from".

That applies to every route that opens a document *as a document* - the file
dialog, Open Recent, and the file the system hands over - and not to following a
link, which does replace in place, because that is what Back exists for. Routing
them all through one decision is what stops the same intent behaving differently
depending on where it was expressed.

Two exceptions, both the same idea. An empty window has nothing to displace, so
the document opens into it. And asking for the document already on screen means
"show me that", not "give me a second copy" - which Open Recent makes easy to
hit, since it lists the current document first.

The platforms differ only in how an instance is asked for. macOS routes every
document to the copy already running and delivers it as an Apple Event, so there
the application starts one with `open -n -a`; running the executable inside the
bundle directly would give a process the window server does not treat as a
second copy. Windows and Linux have no single-instance rule - a file manager
simply runs the executable again - so the application does the same, running
itself with the path. Neither can start anything from a development build, which
is not an application a document can be handed; opening in place is then all
that is left.

The cost is one webview engine per document - a couple of hundred megabytes for
the Qt ports. That is the price of the model Windows and Linux already had, and
it buys a port with no per-window state anywhere: no window list, no map from
window to document, no question about which window a menu command acts on.

### A document can be open twice

The second cost, and the one that is not obvious. "Show me that rather than a
second copy of it" can only be honoured for the document *this* process is
showing, because processes cannot see each other. Open A, open B from it, then
open A again from B, and a second copy of A appears: the instance being asked
has no way to know the first one already has it.

Accepted rather than fixed. Detecting it would mean a registry of open documents
somewhere shared, which is easy; acting on it would mean bringing another
process's window forward, which is per-platform work in three languages, plus
handling entries left behind by an instance that died. That is the
cross-process coordination this model exists to avoid, reintroduced to solve a
redundant window in a viewer that cannot edit anything. The document is
read-only, so the duplicate costs a close.

The alternative - one process with several windows - has no such problem, one
process knowing all of its own documents. It was weighed and rejected: it needs
per-window state everywhere, which the Rust port in particular does not have.

## Empty state

With nothing to reopen - a first run, or a list whose every entry has since
gone - each port shows the shared page shell containing:

```html
<p style='opacity:.6;padding:1rem'>Open a Markdown file to view it.</p>
```

and hides the toolbar's document name, there being nothing to name.

This has no counterpart in the original, which was document-based: a SwiftUI
`DocumentGroup` never presents an empty document window, so macOS puts up the
open panel instead and the situation cannot arise. The ports are ordinary
single-window applications and can be started with no argument, so they need an
answer the original never had to give. It is written down here because it was
invented once, in the Rust port, and the other two spent a while silently
disagreeing by showing a blank view.

## Window chrome

The document is named on the toolbar, at the left of the same row as the icons,
with a menu listing its path - the file, then each enclosing folder out to the
filesystem root. Choosing the file reveals it in the file manager; choosing a
folder opens it. That is the same on every platform.

The title bar is **not** the same on every platform, because the platforms do
not agree about what a title bar is for.

| | Title bar shows |
|---|---|
| Windows, Linux | the application and its version - `Marklens C++ 0.1.0 (39)` |
| macOS | the document alone - `index.md` |

macOS puts the application's name in the menu bar, so a title that repeats it is
a Windows convention applied in the wrong place. Windows and Linux have no menu
bar of their own, so the title is the only place the application can name
itself. With no document open, both show the application's name; an empty title
bar would be worse than a redundant one.

The document therefore appears twice on macOS, in the title bar and on the
toolbar. That is deliberate: the toolbar entry is what carries the path menu,
which the title bar has nowhere to put.

The original hangs that path menu off the macOS proxy icon in the title bar.
Only macOS has such a thing: Qt can show one (`setWindowFilePath`) but Windows
and Linux have no equivalent at all, so drawing the name and its menu in the
toolbar is what lets every port offer the same affordance in the same place on
every platform.

Each port keeps the rule as a pure function taking the convention as an
argument - `titles::forDocument`, `title_for`, `titles::for_document` - rather
than reading the platform where the title is set, so both conventions can be
tested from either machine.

It follows that the window title says nothing about which document is open.
Anything that needs to know - a test, most obviously - has to ask the port, not
read the title.

## Toolbar

Icons, no labels, in this order, pushed to the right:

    back · find · zoom out · zoom in · actual size · export · reveal · reload

which is the original's order with **back** added at the front. That toolbar has
no back button because it opens a link in a new window; these ports replace the
document in place and so need a way back. The glyph is the one the original uses
for that button on iOS, where the same thing happens.

**Open** is deliberately absent, as it is there: a document app opens documents
through File and Open Recent.

The glyphs are not SF Symbols, which are Apple-platform-only and cannot be
redistributed. They are open look-alikes shared by all three ports; see
`shared/icons/ICONS.md` for the substitutions and why two of them are drawn by
hand.

## Find

A bar of its own below the toolbar, hidden until asked for, holding a search
field, the match count (`3 of 12`, or `No matches`), a disclosure button, and
previous, next and close buttons. Escape closes it. Typing searches from the
top; Return and the arrows step.

**All three ports share one search engine**, `shared/web/find.js`, which runs
in the page. The Qt ports drive it through `runJavaScript` and the Rust port
calls it directly. This is not tidiness: `QWebEnginePage::FindFlag` is
`FindBackward` and `FindCaseSensitively` and nothing else, so whole words and
regular expressions cannot be options on top of `findText`, and the Rust port
could never use `window.find` because it reports whether something matched but
not how many. Neither host API can express the contract, so neither is used.

### Options

Four, in a panel under the bar rather than in the bar itself - four readable
labels do not fit on one line, and abbreviating them to `Aa` and `.*` asks the
reader to know what those mean. The same wording in all three ports:

| Option | Default | Effect |
|--------|---------|--------|
| Case sensitive | off | `Needle` stops matching `needle` |
| Whole words only | off | `tap` stops matching `taps` |
| Regular expression | off | `tap(s\|ping)` matches either word |
| Wrap around | **on** | the last match steps round to the first |

Changing any of the first three searches again at once: the click *is* the
deliberate act. Wrap is the exception - it changes what the *next* step does,
not what matches, so re-running on it would throw away your place for nothing.

Whole words is **disabled while a regular expression is in force**. A pattern
brings its own boundaries, and wrapping somebody's pattern in lookarounds
behind their back is worse than refusing the combination.

Whole words is bounded with lookarounds, `(?<!\w)(?:…)(?!\w)`, rather than
`\b`. `\b` is defined against the *pattern's* neighbouring character and so
does the wrong thing whenever a phrase starts or ends with punctuation: `\b`
around `(tap` asks for a word boundary before `(`, which is true in the middle
of a word and false after a space, and matches backwards.

Lookbehind is the one thing the engine needs that is not ancient JavaScript.
Chromium has had it since 62 and JavaScriptCore since Safari 16.4, which
covers Qt WebEngine, WebView2 and current WebKitGTK and WKWebView - but it is
the assertion to check first if whole words misbehaves on a platform nobody
has tried yet.

An invalid pattern is not an error condition. Half-typed patterns are the
normal case - `(foo` is invalid for as long as it takes to reach the closing
bracket - so the bar says `Bad pattern`, shows the message, and finds nothing.

### The results list

The same panel lists every match with the text around it, 40 characters either
side, the match itself picked out. Choosing a row scrolls the document to that
hit and makes it the current one, so the list and the page always agree about
where you are. Stepping with the arrows moves the selected row too.

### What is searched

The document's own text, flattened to one string and searched as a whole
rather than node by node. Searching per node is simpler, but it cannot see a
phrase that spans an element, and `the **bold** word` is three text nodes.

Flattening normalises the way a browser does, because the HTML a Markdown
renderer emits is full of whitespace nobody can see: a run of whitespace
becomes one space, so a phrase matches across a line break in the source; and
a block boundary becomes a line break, so a phrase does **not** match across
the end of one paragraph and the start of the next. Script, style and SVG
content is skipped - replacing nodes inside a rendered mermaid diagram
corrupts it.

A document with more than 5000 matches is being pattern-matched rather than
read; marking stops there and the count is shown as `5000+`.

**A re-render re-runs the search.** Auto-reload rebuilds the page on every save
of the file being read, which throws away everything the search was holding.
Left alone the bar looks broken rather than empty - the count still shows a
number, and stepping through nodes that are no longer in the document moves
nothing on screen. All three ports re-run the current search once the new page
has loaded, if the bar is open and the field is not empty, and the engine
itself notices stale marks (`isConnected` on the first one) and searches again
rather than stepping into detached nodes.

The contract is `shared/spec/fixtures/find_cases.json`, counted against
`find_doc.md`. The Qt ports run every case through the real find bar; the Rust
port has no GUI test to run them from.

## Gotchas (learned the hard way — every webview port hits these)

- **Don't re-navigate from inside a navigation callback.** Following a link
  means loading a new document, but doing that *synchronously* from within the
  webview's navigation hook (Qt `acceptNavigationRequest`, and the equivalent
  elsewhere) re-enters the engine's navigation machinery and **traps/aborts**
  (SIGTRAP, exit 133). Defer the load: Qt uses a queued signal; Tauri should
  post the open onto the next tick / an event rather than acting in the handler.
  Both the Python and C++ ports crashed on the first real link click and were
  fixed by deferring. Guard it with a nav test, not just a render smoke.

- **The web view may answer the keys your menu bar owns.** On Windows,
  WebView2 gets the keystroke before the window's accelerator table and has
  browser accelerators of its own, so `Ctrl+F` opened *its* find bar - floating
  at the top right, counting `5/21`, no list of matches - and the Rust port's
  own bar never appeared. `F3`/`Shift+F3` are its find-again keys, `F5` reloads
  the page out from under the document, and `Ctrl` with plus, minus or zero
  drive a zoom the View menu knows nothing about. Every one of those is a menu
  item in this application.

  It takes two changes, and the first alone looks like a fix without being
  one. `ICoreWebView2Settings3::SetAreBrowserAcceleratorKeysEnabled(false)`,
  reached through Tauri's `with_webview`, stops WebView2 *answering* those
  keys - its find bar stops appearing. It does not hand them to the menu:
  the web view still consumes the keystroke, so the window's accelerator
  table never sees it and the menu item still does not fire. Nothing in the
  host gets a second chance at it. So the page, which is where the focus is,
  has to hear them itself - a `keydown` listener mirroring the accelerators
  in `build_menu` and calling the same actions the menu events call, on
  Windows only. On macOS and Linux the menu does get the key, and a second
  handler there would run the action twice, which for Find means opening the
  bar and closing it again.

  Disabling the browser accelerators is still worth doing on its own account:
  without it, `Ctrl+F` would open WebView2's find bar *as well*.

  Neither Qt WebEngine nor WebKitGTK has accelerators of its own, so this is
  Windows and WebView2 alone - and it is invisible on a Mac, which is the
  trap.

## The fixtures

- `fixtures/render_cases.json` — markdown input → substring assertions on the
  emitted HTML. Assertions are deliberately tolerant (assert `<table>` exists,
  not exact attribute order), so different GFM engines can pass the same
  contract.
- `fixtures/link_cases.json` — (href, document path) → resolved path or null.

## Settings (one file, all three ports)

The ports share their persistent state, so an Open Recent list or a remembered
folder is one list and one folder however you got there. The file is plain JSON,
because the alternative - Qt's `QSettings` - has no backend a Rust program can
read: a registry key on Windows, a plist on macOS, an INI file on Linux.

| Platform | Path |
|----------|------|
| Windows  | `%LOCALAPPDATA%\Marklens\settings.json` |
| macOS    | `~/Library/Preferences/Marklens/settings.json` |
| Linux    | `${XDG_CONFIG_HOME:-~/.config}/Marklens/settings.json` |

That is what Qt calls `GenericConfigLocation` and what Rust's
`dirs::preference_dir()` returns; the two were **measured** to agree on all
three platforms rather than assumed to. Tauri's own `app_config_dir` is keyed by
bundle identifier and cannot agree, so the Rust port derives the path itself.
`MARKLENS_SETTINGS` overrides it, which is what the tests use.

Keys:

| Key | Written by | Meaning |
|-----|-----------|---------|
| `recentFiles` | all three | Newest first, at most 10 |
| `lastOpenDir` | all three | Where the Open dialog starts |
| `toolBarStyle` | the Qt ports | Qt's `ToolButtonStyle`; ignored elsewhere |

Three rules every port implements, and each port's tests pin down:

- **One spelling.** Paths are stored with forward slashes. Qt hands them back
  that way and Python's `str(Path)` does not, so without a rule the same
  document appears twice on Windows.
- **De-duplication folds case on Windows** and nowhere else, because that is
  where filenames are case-insensitive.
- **Writes are read-modify-write.** The file holds keys a given port does not
  own, and replacing the whole document would discard them.

Three applications can hold the file at once; the last writer wins, so a change
made in one is seen by another when that other next reads. Nothing tries harder
than that: this is a recent-files list, not a database.

An Open dialog must ask for `lastOpenDir` explicitly. Left to itself Qt
substitutes its own last-visited directory, which is per-process and resets to
the working directory - the install folder - on every launch, while the native
Windows dialog would use its own per-executable history that the other ports
cannot see.

## Testing

Two layers, and the ports are not level with each other on the second.

**The shared fixtures** above are the contract every port meets, and all three
do: `test_core` (C++), `test_renderer`/`test_links` (Python), `fixtures.rs`
(Rust).

`find_cases.json` is the exception: the engine it tests is JavaScript running
in the page, so it cannot be driven from C++ or Rust natively. The two Qt
ports run it through their GUI tests instead, which is also the only way to
test the bar that drives it.

The link fixtures carry the cases images meet as well as links - an encoded
space in a directory as well as a filename, a UTF-8 escape, and a literal `%` -
since the Rust port resolves images with the same function. The literal `%`
found a bug on its first run: the C++ port decoded `100%.md` to a NUL byte,
because `QUrl::fromPercentEncoding` reads the two characters after every `%`
as hex whether they are hex or not.

**Driving the real application** is the layer that catches what fixtures cannot:
that a document *renders*, rather than merely that the window opened. The worst
bugs found so far were both of that kind - a WebEngine helper that could not
start, so nothing ever rendered while the app looked healthy, and relative
images silently resolving against the wrong folder. C++ and Python cover it with
`smoke_gui` (loads the sample and asserts, via JavaScript, that every image
loaded - including two whose filename has a space, one in Markdown and one as
raw HTML - that mermaid drew, and that code highlighted), `nav_smoke` (clicks a
relative link and asserts the viewer navigated), `find_smoke` (searches, then
re-renders, and asserts the match count came back rather than going blank) and
`find_cases_smoke` (every case in `find_cases.json`, plus the options panel,
the results list and wrap-around, driven through the real bar).

The Rust port has no equivalent, and the obstacle is structural rather than a
missing file. C++ keeps its window code in a library, `marklens_gui`, which the
GUI tests link against. Rust's `lib.rs` holds only the renderer and the link
resolver; the window, the menus and the commands all live in the binary, where
no test can reach them. Closing the gap means moving the application into the
library and adding a second binary to drive it - the arrangement C++ already
has.

Headless is not part of the contract. The Qt tests run under
`QT_QPA_PLATFORM=offscreen` so they work on a CI runner with no display and do
not seize the screen on every build, but they assert on the DOM rather than on
pixels, so a real window would satisfy them equally. Tauri has no offscreen mode
at all, so a Rust GUI test would necessarily use a real window - a reason to
write one, not a reason not to.

## Outstanding

Known gaps, kept here rather than in a port's README because each one is about
all three ports at once. None is a defect in behaviour; the contract above is
met everywhere.

- **No screenshots.** A viewer is a visual program and the README asks the
  reader to take its word for it. To be captured on Windows, not macOS, so the
  three ports appear as a user of the most common platform would meet them.
- **Nothing proves an installer installs.** CI covers more than it did -
  `tests.yml` runs all three suites on all three platforms, `installers.yml`
  packages all three ports on all three and starts the Linux ones from their
  own `.deb`, and `release.yml` builds the macOS images signed, notarised and
  stapled. What none of them does is install for real: Inno Setup actually
  running, a disk image dragged to Applications, a package on a desktop rather
  than a runner. Nor does anything confirm a document *renders* from an
  installed tree - the GUI tests reach the page by linking against the port's
  library, and an installed application has no such seam.
- **The Rust port has no GUI test.** See Testing above; the obstacle is
  structural rather than a missing file.
