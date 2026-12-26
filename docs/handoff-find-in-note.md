# Handoff: find in every view

Branch `duet/find-in-note`, from `main` at 0.7.1. Written by a Duet session for Claude Code on Ricardo's machine.
`carnet` and `carnet-android` have branches of the same name.

## Finished

Lucarne already had Ctrl+F, but only while editing: from the reading view it switched to the editor.

- **Reading view**: Ctrl+F stays there and marks every match, the current one more strongly, also across bold and links.
- **Table view**: it selects the rows that match.
- **Editor**: a match outside the window is now scrolled to. Before, it was selected but stayed out of sight.
- The bar stays open when Ctrl+E changes the view. Ctrl+H (replace) still goes to the editor, where the text can change.

Where it is: `editor_tools.cpp`, `editor_reader.cpp` and `editor.*`. `reader_selection.*` and `table_view.*` are the copies
shared with Carnet: both branches change them the same way, so merge both and keep them in step.

## Half done

Nothing.

## Lucarne on the phone

There is no repository for it: no `lucarne-android` on GitHub, so nothing was changed. On the phone, find in note is only in
Carnet.

## Checked

- It builds on Ubuntu, and `meson test` passes (6).
- Seen in a headless sway: the reading view, the table view and the editor, a match far down, Ctrl+H, Ctrl+E and Esc.

## Never tested

- The bar's buttons by mouse in the reading and table views.
- On Umbriel with Noctalia, with his theme, fonts, scale and corner setting, or built by the PKGBUILD on CachyOS.
- With a very big file.
- The version is not raised, and there is no release.

## To test

1. Ctrl+F in the reading view of a long Markdown file: it stays in the reading view and goes to each match.
2. A phrase that is partly bold, and one that runs into a link.
3. Ctrl+F in a `.csv` table, with a match far down.
4. Ctrl+H from the reading view: it goes to the editor, and Replace and Replace all work as before.
5. In the editor, a match far down is scrolled to.

## Next step

Test the list above, merge together with Carnet's branch, raise the version and release as usual.
