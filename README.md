# Lucarne

Lucarne is a small, independent native Wayland text editor for the Noctalia
desktop. Its name is French for a small roof window. The icon pairs an indigo
page and lavender text with a warm gold caret, alongside Lueur and Luciole.

![Lucarne](docs/screenshot.png)

Lucarne uses the pinned C++23 Noctalia UI toolkit from Luciole for rendering and
controls. Its C++23 application uses Wayland, EGL/OpenGL ES and GLib/GIO directly,
without GTK or Qt. The Wayland and desktop-entry ID is `local.lucarne.Editor`.

## Build and run

On Arch or CachyOS, see the dependencies in [`packaging/arch/PKGBUILD`](packaging/arch/PKGBUILD).
Meson verifies the pinned Luciole source archive on first setup.

```sh
meson setup build
meson compile -C build
meson test -C build --print-errorlogs
./build/lucarne [FILE...]
```

Run `./build/lucarne` to resume your session, or pass one or more local filenames.
Files opened from the shell or a file manager are added to the running editor
when a session bus is available. To pick files from the window, use a desktop
FileChooser portal. On Umbriel this can be
[Luciole's chooser](https://docs.noctalia.dev/luciole/user/file-picker/).

| Shortcut | Action |
| --- | --- |
| `Ctrl+T` / `Ctrl+N` | New tab |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Next / previous tab |
| Drag a tab by its label | Reorder tabs |
| `Ctrl+O` | Open |
| `Ctrl+Shift+O` | Search recent documents |
| `Ctrl+S` / `Ctrl+Shift+S` | Save / Save As |
| `F2`, or double-click a tab | Rename an unsaved tab |
| `Ctrl+W` | Close tab; prompts before discarding unsaved changes. Closing the last tab quits |
| `Ctrl+E` | Reading view of a Markdown document, or table view of a TSV or CSV file, and back to editing |
| Arrows, `Page Up/Down`, `Home/End` in a table | Move the selected row; click a row to select it |
| `Ctrl+C` in a table | Copy the selected row, in the file's own format |
| Arrows, `Page Up/Down`, `Space`, `Home/End` in the reading view | Scroll |
| `Ctrl+C` / `Ctrl+A` in the reading view | Copy the selected text / select everything |
| Click / `Esc` in the reading view | Edit a block in place / show it rendered again |
| Right-click the text | Edit menu: Cut, Copy, Paste, Select All, Undo, Redo; Copy and Select All in the reading view, Copy Row in a table |
| `F5` | Reload the file from disk |
| `Ctrl+Q` | Quit and keep the editing session |
| `Ctrl+F` / `Ctrl+H` | Find, in any view / Find and Replace, which goes to editing |
| `Enter` / `Shift+Enter` in Find | Next / previous match |
| `F3` / `Shift+F3` | Next / previous match while Find is open |
| `Esc` | Close a block edited in the reading view, then Find, then the sidebar |
| `Ctrl+,` | Preferences |
| `Tab` / `Shift+Tab` | Indent / outdent |
| `Ctrl+A`, `Ctrl+X/C/V` | Select all, cut/copy/paste |
| `Ctrl+Z`, `Ctrl+Shift+Z` | Undo, redo |

Markdown documents have a **reading view** (the book button, `Ctrl+E`): headings,
lists, task boxes you can tick, quotes, callouts, code blocks, tables and frontmatter,
in a centred column. Links to websites open in the browser, links to other Markdown
files open in a new tab. The reading view is editable, like Obsidian's Live Preview a block
at a time: click a paragraph, heading, list item, table or code block and it turns into its
Markdown, where you type, while the rest stays rendered. `Esc`, or a click on another block,
shows it rendered again, and a click below the last block starts a new paragraph. Typing there
changes the document as typing in the editor does, with the same undo and saving. Drag to
select text and copy it with `Ctrl+C`; `Ctrl+A` selects everything. The parser comes from
Carnet, its sibling notes app. Each tab remembers which view it shows. Find works here too: it
matches the text as it reads, also across links and bold words, and marks every match.

TSV and CSV files have a **table view** (the table button, `Ctrl+E`): the header row stays
at the top while the rows scroll, every other row is shaded, and each column is sized from
its contents. Only the rows on screen are drawn, so files with thousands of rows scroll
smoothly. CSV follows RFC 4180, so quoted fields may hold commas, quotes and line breaks.
Files that separate fields with semicolons, as spreadsheets write them where the comma is the
decimal mark, are read too; the separator is taken from the first row.
The footer shows the number of rows and columns. Find goes from row to row that holds a match.
Editing stays in the text view.

The **Document** sidebar shows the filename and location, language, encoding,
line endings, indentation settings and text statistics. Syntax coloring is
automatic by filename for Markdown, configuration files, JSON, shell scripts,
Python and C/C++, and by the `#!` line for scripts without an extension; the language
can also be selected per tab. Preferences let
you choose an installed font from a dropdown and adjust its size, wrapping and
the right-margin guide, and switch on a scrollbar (shown only when the text is taller than the
window), line numbers and a highlight on the line being edited.

Lucarne opens local UTF-8 text up to 8 MiB; larger files and binary files are refused with
a message saying why. It retains the UTF-8 BOM, existing line separators (including mixed
endings) and the presence or absence of a final newline. Enter uses the first
line-ending style found in the file. File reads and atomic saves run off the UI
thread; a save is synced to disk before Lucarne reports it, and a new file gets the usual
permissions (your umask), while an existing one keeps its own.

Lucarne watches open files. When another program changes one, a tab without unsaved
edits reloads it, keeping the cursor and the undo history (undo goes back to the text
before the reload). A tab with unsaved edits asks whether to reload and lose them;
otherwise Save As keeps the edited copy. **Reload** (`F5`) re-reads the file at any
time. If another program deletes or moves the file, Save offers to write it again at the
same place.

Closing the window keeps open tabs, unsaved edits, cursor positions, preferences
and recent files in `$XDG_STATE_HOME/lucarne/session.json`
(`~/.local/state/lucarne/session.json` by default). Lucarne checkpoints while you
edit and again on quit. It stores unsaved document contents locally in that
private file. Closing an individual tab explicitly can discard its draft.
The undo history is kept while a tab is open; it is rebuilt after restarting.
If part of the session file cannot be read, the rest is restored and the file as it was
is kept as `session.damaged.json` beside it.

The editor lays out and draws only the lines on screen, so files of several megabytes open at
once and scroll and edit smoothly. Syntax coloring matches again only around each edit, and the
undo history keeps only what each step changed. A single line of several megabytes (minified
JSON, for example) is laid out whole on each edit and is slow to change. IDE features are out of
scope.

## Noctalia colors

Corners follow Noctalia's shell corner-radius setting live, including square corners at zero.

Lucarne watches `$XDG_CONFIG_HOME/lucarne/colors.toml` (`~/.config/lucarne/colors.toml`
by default) and retains the last valid palette if a write is temporarily invalid.
If no Lucarne palette is present, it follows the live Luciole palette generated
by Noctalia. If neither file exists, it uses the built-in dark palette. For a
separate Lucarne palette, use the packaged Noctalia template:

```toml
[theme.templates.user.lucarne]
input_path = "/usr/share/lucarne/noctalia/colors.toml.tpl"
output_path = "$XDG_CONFIG_HOME/lucarne/colors.toml"
```

For a source build, change `input_path` to the absolute path to
[`assets/noctalia/colors.toml.tpl`](assets/noctalia/colors.toml.tpl).
To preview the exact same palette as Luciole without configuring a second
template, enable Luciole's Noctalia template and run:

```sh
LUCARNE_USE_LUCIOLE_PALETTE=1 ./build/lucarne
```

## Build the Arch/CachyOS package

From the project root, create the local source archive and run `makepkg` with the
meson and ninja pinned in `mise.toml` (the other build dependencies come from pacman):

```sh
tar -czf packaging/arch/lucarne-0.7.0.tar.gz --transform='s,^,lucarne-0.7.0/,' \
  meson.build src assets subprojects/luciole.wrap subprojects/packagefiles tests LICENSE README.md
PKGDEST=$PWD/dist mise exec -- makepkg -D packaging/arch -Cfd
```

The recipe takes Lucarne's source from this local archive and verifies the
downloaded Luciole toolkit against its pinned checksum. The package registers
Lucarne for `text/plain` in **Open With**.

## License

Lucarne is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License, version 3 or (at your option) any later version. See [LICENSE](LICENSE). Code from other projects keeps its original license; see Credits.

## Credits

Thanks to these open source projects:

- [Luciole](https://github.com/noctalia-dev/luciole) (MIT): the Noctalia UI toolkit Lucarne is built on, pinned in `subprojects/`, with the editor patches in `subprojects/packagefiles/luciole/`.
- [Noctalia](https://github.com/noctalia-dev/noctalia) (MIT): the desktop shell whose palette and look Lucarne follows.
