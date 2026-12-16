// Marklens's data module: everything that reads a file or needs a regular
// expression, which Contract has neither of. The view is app.contract.
//
// Ported from the Rust port (rust/src-tauri/src/links.rs) and the shared find
// engine (shared/web/find.js); see shared/spec/SPEC.md for the behaviour.
import type { Answer, Sources } from './app.contract.d.ts';

// `doc:/` is what the pickers hand out: a file or folder the person chose.
// `doc.keep` lets the host remember them, which is Open Recent.
export const grants = 'fs.read doc:/\ndoc.keep';

// ---- documents --------------------------------------------------------------

const LIST_ITEM = /^ {0,3}([-*+]|\d{1,9}[.)])(\s|$)/;
const FENCE = /^( {0,3})(`{3,}|~{3,})/;
const HEADING = /^ {0,3}#{1,6}(\s|$)/;

/** The document cut where a Markdown parser cuts it, since Contract renders
 * one `text` per block (contract/reference/docs/recipes/long-text.md). A
 * fenced code block and a list stay whole across their blank lines. */
function splitBlocks(source: string): string[] {
  const lines = source.replace(/\r\n?/g, '\n').split('\n');
  const blocks: string[] = [];
  let cur: string[] = [];
  let fence: string | null = null;
  let fenceOwnsBlock = false;
  let inList = false;

  const flush = () => {
    if (cur.length) blocks.push(cur.join('\n'));
    cur = [];
    inList = false;
  };
  const nextNonBlank = (from: number): string | null => {
    for (let j = from + 1; j < lines.length; j++) if (lines[j].trim() !== '') return lines[j];
    return null;
  };

  for (let i = 0; i < lines.length; i++) {
    const line = lines[i];

    if (fence !== null) {
      cur.push(line);
      const close = FENCE.exec(line);
      if (close && close[2][0] === fence[0] && close[2].length >= fence.length && line.trim() === close[2]) {
        fence = null;
        if (fenceOwnsBlock) flush();
      }
      continue;
    }

    const open = FENCE.exec(line);
    if (open) {
      // A fence indented under a list item belongs to the item.
      fenceOwnsBlock = !(inList && open[1].length > 0);
      if (fenceOwnsBlock) flush();
      fence = open[2];
      cur.push(line);
      continue;
    }

    if (line.trim() === '') {
      if (inList) {
        const next = nextNonBlank(i);
        if (next !== null && (/^\s{2,}\S/.test(next) || LIST_ITEM.test(next))) {
          cur.push(line);
          continue;
        }
      }
      flush();
      continue;
    }

    if (HEADING.test(line)) {
      flush();
      blocks.push(line);
      continue;
    }

    if (cur.length === 0 && LIST_ITEM.test(line)) inList = true;
    cur.push(line);
  }
  flush();
  return blocks;
}

/** A block's words as a reader sees them, for Find: the markers gone and the
 * whitespace collapsed, as find.js flattens the page. */
function plainOf(block: string): string {
  return block
    .replace(/^ {0,3}(`{3,}|~{3,}).*$/gm, '')
    .replace(/!\[([^\]]*)\]\([^)]*\)/g, '$1')
    .replace(/\[([^\]]*)\]\([^)]*\)/g, '$1')
    .replace(/^ {0,3}#{1,6}\s+/gm, '')
    .replace(/^\s*>\s?/gm, '')
    .replace(/^\s*([-*+]|\d+[.)])\s+(\[[ xX]\]\s+)?/gm, '')
    .replace(/\*\*|__|~~|`/g, '')
    .replace(/\|/g, ' ')
    .replace(/\s+/g, ' ')
    .trim();
}

// ---- links (links.rs) -------------------------------------------------------

/** An absolute URL that is not a file: for the browser, not the viewer. */
function isExternal(href: string): boolean {
  return /^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(href) && !/^file:/i.test(href);
}

/** Percent-decoding that leaves a `%` which begins no escape alone, so
 * `100%.md` names `100%.md` (the bug the C++ port's link fixtures found). */
function percentDecode(s: string): string {
  return s.replace(/(%[0-9A-Fa-f]{2})+/g, (run) => {
    try {
      return decodeURIComponent(run);
    } catch {
      return run;
    }
  });
}

/** `href` resolved against the folder holding `docPath`, or null for nothing
 * to resolve (empty, or a bare fragment). The fragment is dropped. A `doc:/`
 * path cannot climb above the folder that was chosen: `doc:/<n>` is its root. */
function resolveRelative(href: string, docPath: string): string | null {
  const pathPart = href.split('#')[0];
  if (!pathPart) return null;
  const parts = docPath.split('/'); // ["doc:", "<n>", ...]
  const root = parts.slice(0, 2);
  const rest = parts.slice(2, -1);
  for (const seg of percentDecode(pathPart).split('/')) {
    if (seg === '' || seg === '.') continue;
    if (seg === '..') rest.pop();
    else rest.push(seg);
  }
  return [...root, ...rest].join('/');
}

/** Links to other documents become this app's own `/doc/…` route, so the
 * router is the Back stack. External links are left for the browser. */
function rewriteLinks(block: string, docPath: string): string {
  return block.replace(/(?<!!)\[([^\]]*)\]\(([^)\s]+)([^)]*)\)/g, (whole, label, href, title) => {
    if (isExternal(href) || href.startsWith('#')) return whole;
    const target = resolveRelative(href, docPath);
    if (target === null) return whole;
    const route = /\.(md|markdown)$/i.test(target) ? 'doc' : 'folder';
    return `[${label}](/${route}/${encodeURIComponent(target)}${title})`;
  });
}

// ---- find (find.js) ---------------------------------------------------------

const CONTEXT = 40;
const MAX_HITS = 5000;

function escapeLiteral(s: string): string {
  return s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
}

function compile(phrase: string, caseSensitive: boolean, wholeWord: boolean, regex: boolean) {
  let body = regex ? phrase : escapeLiteral(phrase);
  // Whole words is off while a pattern is in force: it brings its own bounds.
  if (wholeWord && !regex) body = `(?<!\\w)(?:${body})(?!\\w)`;
  try {
    return { pattern: new RegExp(body, 'g' + (caseSensitive ? '' : 'i')), error: '' };
  } catch (e) {
    return { pattern: null, error: e instanceof Error ? e.message : String(e) };
  }
}

// ---- reading ----------------------------------------------------------------

function nameOf(path: string): string {
  return path.slice(path.lastIndexOf('/') + 1);
}

async function readText(storage: Parameters<Sources['loadDocument']>[2], path: string): Promise<string> {
  storage.fs.watch(path); // auto-reload: the host asks again when the file changes
  return new TextDecoder().decode(await storage.fs.readFile(path));
}

const sources: Sources = Object.freeze({
  loadDocument: async ([path], _store, storage) => {
    if (!path) return { name: '', path: '', blocks: [] };
    const text = await readText(storage, path);
    const blocks = splitBlocks(text).map((b, id) => ({ id, text: rewriteLinks(b, path) }));
    return { name: nameOf(path), path, blocks };
  },

  loadFolder: async ([path], _store, storage) => {
    if (!path) return { name: '', path: '', items: [] };
    storage.fs.watch(path);
    const names = await storage.fs.readdir(path);
    const items = [];
    for (const name of names) {
      if (name.startsWith('.')) continue;
      const child = `${path}/${name}`;
      const stat = await storage.fs.stat(child);
      if (stat.isDirectory || /\.(md|markdown)$/i.test(name)) {
        items.push({ name, path: child, isDir: stat.isDirectory });
      }
    }
    items.sort((a, b) => (a.isDir === b.isDir ? a.name.localeCompare(b.name) : a.isDir ? -1 : 1));
    return { name: nameOf(path), path, items };
  },

  recentDocuments: async (_args, _store, storage) => {
    storage.fs.watch('doc:/');
    const kept = await storage.fs.recentDocuments();
    return kept.slice(0, 10).map((k) => ({ path: k.path, name: k.name, kind: k.kind }));
  },

  findMatches: async ([path, phrase, caseSensitive, wholeWord, regex], _store, storage) => {
    const none = { count: 0, capped: false, error: '', hits: [] };
    if (!path || !phrase) return none;
    const { pattern, error } = compile(phrase, caseSensitive, wholeWord, regex);
    if (!pattern) return { ...none, error };
    const text = await readText(storage, path);
    const hits = [];
    let capped = false;
    splitBlocks(text).forEach((block, blockId) => {
      if (capped) return;
      const flat = plainOf(block);
      pattern.lastIndex = 0;
      let m: RegExpExecArray | null;
      while ((m = pattern.exec(flat)) !== null) {
        if (m[0] === '') {
          pattern.lastIndex++; // an empty match finds nothing and would loop
          continue;
        }
        if (hits.length === MAX_HITS) {
          capped = true;
          return;
        }
        const start = m.index;
        const end = start + m[0].length;
        hits.push({
          id: hits.length,
          block: blockId,
          before: (start > CONTEXT ? '…' : '') + flat.slice(Math.max(0, start - CONTEXT), start),
          hit: m[0],
          after: flat.slice(end, end + CONTEXT) + (flat.length - end > CONTEXT ? '…' : ''),
        });
      }
    });
    return { count: hits.length, capped, error: '', hits };
  },
});

export const answer: Answer = (source, args, store, storage, native) =>
  sources[source](args, store, storage, native);
