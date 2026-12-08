"""A sheet's text wider than its cell, placed as the desktop's grid places it (ibSpreadsheetDescription::IsCellWrapped):
Auto runs on over the empty cell after it, and where it has no room to - the cell after it taken, the text not aligned
left, or the sheet's end reached with the text still wider - breaks onto further lines in a row whose height follows its
text, the row growing to them; in a row of its own height it is cut. Wrap breaks always, Clip never runs on, Mask shows a
text too wide as `#`."""
import unittest

from harness import PageTest, tab

LONG = 'Cable, copper, three cores of two and a half square millimetres, a drum of one hundred metres'

# A cell's placement (ibSpreadsheetCellDescription::ibFitMode) and wx's alignment flag, as a cell keeps them.
CLIP, WRAP, MASK = 5, 6, 7
RIGHT = 0x200

# Three columns of the default width, so a text in the first has a cell after it.
COLS = {'sizes': [{'at': col, 'size': 70} for col in range(3)]}

PLACED = """async (sheet) => {
	const { drawSheet } = await import('/pub/src/spreadsheet/sheet.js');
	const table = drawSheet(sheet, { gridLines: true, labels: false, onCell: () => {} });
	document.body.append(table);
	// A masked text is measured once the sheet is laid out (sheet.js, maskText).
	await new Promise(requestAnimationFrame);
	await new Promise(requestAnimationFrame);
	const cell = table.querySelector('td[data-row="0"][data-col="0"]');
	return { spills: cell.classList.contains('spills'), wraps: cell.classList.contains('wraps'),
		masked: cell.classList.contains('masked'), mask: cell.dataset.mask ?? '', text: cell.textContent,
		height: cell.parentElement.getBoundingClientRect().height };
}"""


def sheet(look, after=None, rows=None, last=None, text=LONG):
    """The long text in the first cell of the first row, looking as `look` says — the sheet's one style, as the server
    writes a look (ibSpreadsheetDescriptionMemory::WriteNode); `after`, a text in the cell after it; `last`, in the
    sheet's last column."""
    cells = [{'row': 0, 'col': 0, 'value': text, **({'style': 0} if look else {})}]
    if after is not None:
        cells.append({'row': 0, 'col': 1, 'value': after})
    if last is not None:
        cells.append({'row': 0, 'col': 2, 'value': last})
    return {'styles': [look] if look else [], 'cells': cells, 'cols': COLS, **({'rows': rows} if rows else {})}


class ASheetCell(PageTest):
    def placed(self, node):
        page = self.start({'tabs': [tab()]})
        return page.evaluate(PLACED, node)

    def test_auto_runs_on_over_the_empty_cell_after_it(self):
        placed = self.placed(sheet({}, last='100'))
        self.assertTrue(placed['spills'])
        self.assertFalse(placed['wraps'])
        self.assertLess(placed['height'], 20)

    def test_auto_that_fits_before_the_sheets_end_runs_on(self):
        placed = self.placed(sheet({}, text='Sales (New York)'))
        self.assertTrue(placed['spills'])
        self.assertFalse(placed['wraps'])
        self.assertLess(placed['height'], 20)

    def test_auto_still_wider_at_the_sheets_end_breaks_into_lines_and_the_row_grows(self):
        placed = self.placed(sheet({}))
        self.assertFalse(placed['spills'])
        self.assertTrue(placed['wraps'])
        self.assertGreater(placed['height'], 30)

    def test_auto_breaks_into_lines_where_the_cell_after_it_is_taken_and_the_row_grows(self):
        placed = self.placed(sheet({}, after='100'))
        self.assertFalse(placed['spills'])
        self.assertTrue(placed['wraps'])
        self.assertGreater(placed['height'], 30)

    def test_auto_aligned_right_breaks_into_lines_rather_than_run_on(self):
        placed = self.placed(sheet({'alignHorz': RIGHT}))
        self.assertFalse(placed['spills'])
        self.assertTrue(placed['wraps'])

    def test_auto_in_a_row_of_its_own_height_is_cut(self):
        placed = self.placed(sheet({}, after='100', rows={'sizes': [{'at': 0, 'size': 15}]}))
        self.assertFalse(placed['spills'])
        self.assertFalse(placed['wraps'])
        self.assertLess(placed['height'], 20)

    def test_wrap_breaks_into_lines_with_the_cell_after_it_empty(self):
        placed = self.placed(sheet({'fit': WRAP}))
        self.assertFalse(placed['spills'])
        self.assertTrue(placed['wraps'])

    def test_clip_neither_runs_on_nor_breaks(self):
        placed = self.placed(sheet({'fit': CLIP}))
        self.assertFalse(placed['spills'])
        self.assertFalse(placed['wraps'])

    def test_mask_shows_a_text_too_wide_as_hashes_and_keeps_it(self):
        placed = self.placed(sheet({'fit': MASK}))
        self.assertFalse(placed['spills'])
        self.assertFalse(placed['wraps'])
        self.assertTrue(placed['masked'])
        self.assertRegex(placed['mask'], r'^#+$')
        self.assertEqual(placed['text'], LONG)

    def test_mask_shows_a_text_that_fits_as_it_is(self):
        placed = self.placed(sheet({'fit': MASK}, text='12.50'))
        self.assertFalse(placed['masked'])
        self.assertEqual(placed['text'], '12.50')


GROWN = """async (sheet) => {
	const { drawSheet, growSheet } = await import('/pub/src/spreadsheet/sheet.js');
	const frame = document.createElement('div');
	frame.style.cssText = 'width: 400px; height: 300px; overflow: auto';
	document.body.append(frame);
	const table = drawSheet(sheet, { gridLines: true, labels: true, onCell: () => {} });
	frame.append(table);
	const cells = () => table.querySelectorAll('td').length;
	const fill = () => growSheet(table, frame.clientWidth, frame.clientHeight, { gridLines: true });
	fill();
	const shown = cells();
	// Its tab hidden: the frame reads nothing wide and nothing high, as the spreadsheet's observer hands it on
	// (spreadsheet.js, fill).
	frame.hidden = true;
	const grewHidden = fill();
	const hidden = cells();
	frame.hidden = false;
	const grewShown = fill();
	return { shown, grewHidden, hidden, grewShown, again: cells() };
}"""


class ASheetFilledOut(PageTest):
    def test_hidden_it_does_not_grow_and_shown_again_it_is_as_it_was(self):
        # The home page's reports grew by a column and a row each time a document was opened over them and closed:
        # ten times, and they took seconds to be shown again (2026-12-08).
        page = self.start({'tabs': [tab()]})
        grown = page.evaluate(GROWN, sheet({}))
        self.assertFalse(grown['grewHidden'])
        self.assertEqual(grown['hidden'], grown['shown'])
        self.assertFalse(grown['grewShown'])
        self.assertEqual(grown['again'], grown['shown'])


JOINED = """async ([sheet, part]) => {
	const { joinSheet } = await import('/pub/src/spreadsheet/sheet.js');
	return joinSheet(sheet, part);
}"""


class ASheetReadAPartAtATime(PageTest):
    def test_parts_joined_each_cell_with_its_own_look_and_the_sheets_end_once(self):
        """Each part writes the looks of its own cells (ibFetchSpreadsheet): the first style of one part is not the
        first of the other. The rows' bands go on, the sheet's end (its largest break) once; the columns' and the
        freeze are the sheet's."""
        first = {'styles': [{'fit': CLIP}], 'cells': [{'row': 0, 'col': 0, 'value': 'a', 'style': 0}],
                 'rows': {'breaks': [3], 'sizes': [{'at': 0, 'size': 20}]}, 'cols': COLS, 'freeze': {'row': 1}}
        rest = {'styles': [{'fit': WRAP}], 'cells': [{'row': 2, 'col': 0, 'value': 'b', 'style': 0}],
                'rows': {'breaks': [3, 2]}, 'cols': COLS, 'freeze': {'row': 1}}
        page = self.start({'tabs': [tab()]})
        joined = page.evaluate(JOINED, [first, rest])
        self.assertEqual(joined['cells'], [{'row': 0, 'col': 0, 'value': 'a', 'fit': CLIP},
                                           {'row': 2, 'col': 0, 'value': 'b', 'fit': WRAP}])
        self.assertNotIn('styles', joined)
        self.assertEqual(joined['rows'], {'breaks': [2, 3], 'sizes': [{'at': 0, 'size': 20}]})
        self.assertEqual(joined['cols'], COLS)
        self.assertEqual(joined['freeze'], {'row': 1})


if __name__ == '__main__':
    unittest.main()
