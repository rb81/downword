# Downword for Linux

Qt 6 / C++ rewrite of Downword, distributed as a Flatpak (`io.github.rb81.downword`)
for Fedora Kinoite and other distributions.

Downword is a Markdown editor that renders your text with the look and freedom
of a word processor while the file on disk stays plain Markdown.

## Features

- Tabbed editor with open/save and unsaved-changes guards
- Studio chrome: dark icon rail, header bar, formatting ribbon, status bar,
  and a page-on-canvas editor surface (ported from the macOS Studio design)
- Built-in Markdown engine (`src/markdown/`): parser, serializer and a renderer
  onto `QTextDocument` that round-trips canonical Markdown byte for byte
- Headings, emphasis, code, links, images, lists and tasks, quotes,
  tables, dividers, front matter and HTML blocks
- Inline formatting via ribbon or shortcuts: bold, italic, underline
  (saved as `<u>…</u>`), strikethrough, highlight (saved as `==…==`),
  inline code, links, and heading
  levels 1-6 — all round-trip to Markdown
- One spacing rule: the visible gap between any two blocks is the same
  whatever they are, headings get a little more room above, items of a compact
  list sit closer together, and every page starts and ends on its margin
- Zoom (50–300%, or fit width) and Focus mode
- Export to Word, plain text or PDF, and printing (Ctrl+P). Documents that
  have never been saved are saved before export
- Ctrl+Enter leaves a code block, list, quote, or the last table cell;
  Shift+Enter breaks a line within a paragraph, heading, or cell
- Click the header title to rename the file, the folder name to browse it in
  Workspace, or the word count to open Contents
- Block editing: list/quote/code toggles, indent and outdent, Enter/Tab
  behaviors, boundary joins, and insert divider, table, line break, or a
  one-time table of contents (ribbon + Format menu). Ribbon tools move into
  an overflow menu when the window is narrow
- Table editing: Tab/Shift-Tab move between cells (Tab on the last cell
  appends a row), arrow keys move structurally between same-column cells,
  Enter moves to the cell below and out of the table from the last row (at the
  first cell's start it opens a line above), Shift+Enter inserts an in-cell
  hard break (`<br>`), pasted lines stay in the cell as line breaks, and a
  right-click menu inside a table offers row/column add, move, delete,
  column sort, and delete table — all round-trip byte-exact
- Rectangular cell selection: Shift+arrows grow a cell rectangle inside a
  table (from a cell's edge line), painted as a highlight; copy writes the
  rect as a GFM table plus TSV, cut/delete empty its cells as one undo
  step, typing fills the first cell, and inline formatting applies to
  every cell of the rect (bold is refused when it reaches the header row)
- Sidebar panes (rail or Ctrl+1-6): Documents (open tabs + recents),
  Workspace (folder tree of Markdown files), Contents (heading outline with
  current-section tracking and section reordering), Search (find and replace
  in the document, or find text in every document of the workspace), Assistant,
  and Document (statistics, and the typeface, page and image settings of the
  open document alone)
- Workspace: create, rename (F2), duplicate, move by dragging, and trash
  documents and folders in the tree; drop documents from elsewhere to copy
  them in. Links and media follow, and so do open tabs. The filter and Open
  Quickly (Ctrl+Shift+O) find documents by any part of their name or folder
- Renaming a document takes its media folder and saved chats along
- Links: Ctrl+click (or the context menu) opens a web address, another
  document, or a section of either. A linked document that doesn't exist can
  be found or created
- Clipboard carries Markdown: copy writes the selection's Markdown source
  (whole blocks keep their structure, partial paragraphs copy inline-only),
  cut is copy + the normalized delete as one undo step, and paste parses
  Markdown back into structure — so copy/paste round-trips like the file
  on disk
- Source mode (status bar Markdown/Document toggle): shows the raw Markdown
  source in a plain monospace view; toggling back re-renders, and saving in
  source mode writes the text exactly as typed
- Images: files are found relative to the document and shown at their natural
  size, never wider than the text. Images on the web stay blocked until you
  load one, all of a document's, or allow them in Preferences. A card says
  why an image can't be shown and offers what helps. PDF, print and Word
  exports include them. When a document's media folder has gone missing,
  choose it once to put it back under the right name
- Adding images: from the toolbar, by dropping or pasting files and
  screenshots, or from a web address. Files are copied into a
  `<document>_media` folder next to the document. The context menu edits the
  description, replaces the image or sets its size, which makes a smaller
  copy and keeps the original. Sizing a loaded web image first saves it with
  the document
- Spelling: misspelled words are underlined in the page, and the context menu
  suggests corrections, ignores a word or adds it to your dictionary. Uses
  Hunspell and the dictionaries for your desktop's languages; Preferences says
  what is missing
- Writing assistant (rail, Ctrl+5): works on the open document with the AI
  provider you choose (OpenAI, Anthropic, Gemini, OpenRouter, Ollama,
  OpenAI-compatible). Edits appear live and can be shown, reviewed as a
  diff, or reverted, and every turn is a checkpoint you can restore. Each
  document keeps its own chats. Attach files and images, choose a model per
  chat, and see how much context is in use. The editor's context menu offers
  writing commands. API keys are kept encrypted with the per-app master secret
  from the XDG Secret portal (never in plaintext files), and plain-HTTP
  endpoints are refused unless explicitly allowed
- Preferences (rail gear), searchable: appearance and seven colour themes
  applied at once, cursor and opening behaviour, default typefaces, page
  format (A4 or Letter from the system's paper setting until you choose),
  text size and direction with a live preview, provider profiles with
  a model browser, connection test and context limits, and storage: what is
  kept on the computer, how long, cleaning up, and clearing AI history
- Recovery: unsaved work is kept every 30 seconds and offered again after a
  crash, including documents that never had a file. Saving asks first when
  another app changed the file
- Picks up where you left off: the last document and folder reopen, and each
  document keeps its own zoom, typeface and page choices outside the file
- One window: opening a file from the file manager adds it to the running app

## Tests

```bash
cd build && ctest --output-on-failure
```

Twenty-seven suites: shell, markdown, table, editing, navigation (outline extraction,
literal search, recents store), panes (sidebar interactions through the real
MainWindow), clipboard (copy-as-Markdown, cut normalization, paste round-
trips), surfaces (quote bands and code surfaces), perf (300k-word budgets), spacing (painted gaps between
every pair of blocks, first and last on the page), layout (after every edit
the geometry equals a fresh render of the same Markdown), tableedit (cell navigation,
row/column commands, sort, delete, in-cell hard breaks, and rectangular
cell selection vs the macOS table tests), sourcemode (canonical source
on entry, write-as-typed save, re-render on leave, dirty tracking, and
chrome wiring), and assistant (provider catalog vs the macOS defaults,
request wire shapes, response parsing, the secret store, and the chat
client end-to-end against a loopback mock server). Five more cover the
assistant's layers: storage, agent (tool calls and draft edits), aisettings
(profiles and model catalog), liveedit (streamed edits as one undo step),
and workspace (whole turns against a real document with a scripted model,
versions, retry, saved chats, and attachments); assistantpane tests the pane
itself. Preferences (stored defaults
and document styling) and settingsview (the pages themselves: layout at every
width, search, unsaved changes, cleanup) cover the settings. Session covers
recovery, what is remembered for each document, and what returns at launch.
Images covers finding, blocking, downloading (from a local test server),
laying out and exporting pictures, and adding, resizing and moving them.
Files covers renaming, moving and copying documents with their media, and what
follows them: links, open tabs, unsaved work and history.
Workspaceindex covers listing a folder, ranking names, searching its text and
resolving links between documents.
Spelling runs with a stand-in for Hunspell.
Each test keeps its settings and data inside the build folder.

## Visual check

```bash
QT_QPA_PLATFORM=offscreen ./build/visual_check <output-dir> [width] [pointSize]
```

Renders a document covering every block and inline type to PNG and dumps
per-block layout metrics, for auditing the renderer. Document surfaces (quote bands with accent bars, code
block surfaces) paint into the PNG exactly as they do in the editor.

`perf_check` renders a 300k-word document and asserts the performance
budgets; `spacing_check` measures rendered gaps between block pairs and
compares them with the spacing rule. Both run as part of `ctest`.

`studio_shot <out.png> [width] [height] [paneIndex]` renders the full app
chrome to a PNG; a pane index (rail order, 0-5) captures that sidebar pane
with staged sample data.

`assistant_shot <directory> [width] [height]` renders the assistant in each
of its states, from the first visit to a failed request.

## Requirements

- Qt 6.5+ (Widgets, PrintSupport, Test, Svg, Network, DBus), zlib, CMake 3.22+, a C++20 compiler
- Optional, found when the app runs: Hunspell 1.6+ with a dictionary (spelling)
  and `pdftotext` from poppler-utils (PDF attachments). The Flatpak brings
  `pdftotext`
- For Flatpak: Flatpak, `org.flatpak.Builder`, and the KDE 6.12 runtime and SDK

## Build

```bash
cmake -S . -B build -G Ninja
cmake --build build
./build/downword [file.md]
```

## Flatpak

```bash
flatpak run org.flatpak.Builder --force-clean --sandbox --user --install \
  --install-deps-from=flathub-dev build-dir io.github.rb81.downword.yml
flatpak info --user --show-permissions io.github.rb81.downword
flatpak run --user --unshare=network --nofilesystem=host:reset io.github.rb81.downword
```

The build command uses the configured `flathub-dev` remote for the SDK and
runtime. It builds the Git tag and commit pinned in the manifest, not the
current checkout. The final command disables network access for the test run;
omit `--unshare=network` to test the writing assistant.

Release bundles will be available for x86_64 and ARM64. Download the bundle for
your architecture and install it with `flatpak install --user <file.flatpak>`.
The KDE runtime must be available from a configured remote. To update, install
the newer bundle; bundles do not provide automatic updates.

To prepare a release, publish a tag matching the version in `CMakeLists.txt`,
then run the **Prepare release** workflow with that tag. It tests the tagged
commit and proposes the manifest pin update as a pull request. Allow GitHub
Actions to create pull requests in the repository settings. When that change
is merged, CI tests the tagged commit, builds both bundles, checks startup,
and publishes the GitHub release with checksums.

Settings are kept in
`~/.var/app/io.github.rb81.downword/config/downword.app/Downword.conf`. While the
app runs it works on a copy in memory-backed storage and writes that file in the
background, so a slow disk doesn't hold up the window.

If the window is slow to respond, this prints what is holding it up (pane
switches, slow events, keyring calls, folder name lookups and how long the
settings took to write):

```bash
flatpak run --env=QT_FORCE_STDERR_LOGGING=1 \
  --env="QT_LOGGING_RULES=downword.timing.info=true" io.github.rb81.downword
```

## Sandbox policy

No manual permission grants. Files and folders come from the XDG portals
(file chooser, document portal); network is declared in the manifest; API keys
use the XDG Secret portal, which needs no extra permission. Where something is
unavailable the app explains it in-app.

Folders are shown by their real names when the document portal reports them
(xdg-desktop-portal 1.19 or later).

## Credits

Interface icons are from [Tabler Icons](https://tabler.io/icons), MIT License.
Provider marks belong to their owners and only identify their services.

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).
