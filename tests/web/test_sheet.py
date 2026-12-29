"""A sheet's text wider than its cell, placed as the desktop's grid places it (ibSpreadsheetDescription::IsCellWrapped):
Auto runs on over the empty cells beside it - after it aligned left, before it aligned right, both ways centred - and where
it has no room to - the cell there taken, or the sheet's end reached with the text still wider - breaks onto further lines in a row whose height follows its
text, the row growing to them; in a row of its own height it is cut. Wrap breaks always, Clip never runs on, Mask shows a
text too wide as `#`."""
import base64
import unittest

from harness import PageTest, tab
from test_printing import sheet_tab

LONG = 'Cable, copper, three cores of two and a half square millimetres, a drum of one hundred metres'

# A cell's placement (ibSpreadsheetCellDescription::ibFitMode) and wx's alignment flag, as a cell keeps them.
CLIP, WRAP, MASK = 5, 6, 7
RIGHT = 0x200
CENTRE = 0x900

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


# Where the text of the cell at `col` of the first row stands, against the cells' edges.
STANDS = """async ([sheet, col]) => {
	const { drawSheet } = await import('/pub/src/spreadsheet/sheet.js');
	const table = drawSheet(sheet, { gridLines: true, labels: false, onCell: () => {} });
	document.body.append(table);
	await new Promise(requestAnimationFrame);
	await new Promise(requestAnimationFrame);
	const cell = table.querySelector(`td[data-row="0"][data-col="${col}"]`);
	const edges = cell.getBoundingClientRect();
	const run = cell.querySelector('.run');
	const range = document.createRange();
	range.selectNodeContents(run?.firstElementChild ?? cell);
	const text = range.getBoundingClientRect(), box = (run ?? cell).getBoundingClientRect();
	return { runs: cell.classList.contains('runs'), wraps: cell.classList.contains('wraps'), text: cell.textContent,
		left: text.left - edges.left, right: text.right - edges.right, boxLeft: box.left - edges.left,
		boxRight: box.right - edges.right, height: cell.parentElement.getBoundingClientRect().height };
}"""


# The column of the cell seen at the middle of each column of the first row, on the line its text stands on.
SEEN = """async (sheet) => {
	const { drawSheet } = await import('/pub/src/spreadsheet/sheet.js');
	const table = drawSheet(sheet, { gridLines: true, labels: false, onCell: () => {} });
	// over the page's window: what is asked is what is seen
	const frame = document.createElement('div');
	frame.style.cssText = 'position: fixed; inset: 0; z-index: 1000';
	frame.append(table);
	document.body.append(frame);
	await new Promise(requestAnimationFrame);
	await new Promise(requestAnimationFrame);
	const { left } = table.querySelector('td[data-row="0"][data-col="0"]').getBoundingClientRect();
	const range = document.createRange();
	range.selectNodeContents(table.querySelector(`td[data-row="0"][data-col="${sheet.cells[0].col}"]`));
	const line = range.getBoundingClientRect();
	const { cols } = sheet;
	const seen = cols.sizes.map(({ at, size }) =>
		Number(document.elementFromPoint(left + (at + 0.5) * size, (line.top + line.bottom) / 2).closest('td').dataset.col));
	frame.remove();
	return seen;
}"""


def aligned(align, col=2, cols=5, text='Head of the department', **others):
    """A text at `col` of the first row aligned so, in a sheet of `cols` columns; `others` - c0='Left' - texts beside it."""
    cells = [{'row': 0, 'col': col, 'value': text, 'alignHorz': align}]
    cells += [{'row': 0, 'col': int(place[1:]), 'value': value} for place, value in others.items()]
    return {'cells': cells, 'cols': {'sizes': [{'at': at, 'size': 70} for at in range(cols)]}}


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

    def test_auto_aligned_right_in_the_first_column_breaks_into_lines(self):
        placed = self.placed(sheet({'alignHorz': RIGHT}))
        self.assertFalse(placed['spills'])
        self.assertTrue(placed['wraps'])

    def stands(self, node, col=2):
        page = self.start({'tabs': [tab()]})
        return page.evaluate(STANDS, [node, col])

    def test_auto_aligned_right_runs_back_over_the_empty_cells_before_it(self):
        stands = self.stands(aligned(RIGHT))
        self.assertTrue(stands['runs'])
        self.assertFalse(stands['wraps'])
        self.assertEqual(stands['text'], 'Head of the department')
        self.assertLess(stands['height'], 20)
        self.assertLess(stands['left'], -5)
        self.assertAlmostEqual(stands['right'], -3, delta=2)

    def test_auto_centred_runs_on_both_ways_and_stays_centred_on_its_cell(self):
        stands = self.stands(aligned(CENTRE, c0='1'))
        self.assertTrue(stands['runs'])
        self.assertLess(stands['height'], 20)
        self.assertLess(stands['left'], -5)
        self.assertGreater(stands['right'], 5)
        self.assertAlmostEqual(stands['left'], -stands['right'], delta=2)

    def test_auto_aligned_right_breaks_where_the_cell_before_it_is_taken(self):
        stands = self.stands(aligned(RIGHT, c1='100'))
        self.assertFalse(stands['runs'])
        self.assertTrue(stands['wraps'])
        self.assertGreater(stands['height'], 25)

    def test_auto_aligned_right_stopped_further_off_is_cut_there(self):
        stands = self.stands(aligned(RIGHT, text=LONG, c0='1'))
        self.assertTrue(stands['runs'])
        self.assertLess(stands['height'], 20)
        self.assertAlmostEqual(stands['boxLeft'], -70, delta=3)

    def test_where_two_texts_meet_the_left_one_has_the_columns_it_reaches(self):
        stands = self.stands(aligned(RIGHT, col=4, text=LONG, c0='Head of the department'), col=4)
        self.assertTrue(stands['runs'])
        self.assertAlmostEqual(stands['boxLeft'], -140, delta=3)

    def test_a_text_typed_beside_one_run_back_breaks_it_and_taken_away_lets_it_run_again(self):
        page = self.start({'tabs': [tab()]})
        states = page.evaluate("""async (sheet) => {
	const { drawSheet, setCellText } = await import('/pub/src/spreadsheet/sheet.js');
	const table = drawSheet(sheet, { gridLines: true, labels: false, onCell: () => {} });
	document.body.append(table);
	await new Promise(requestAnimationFrame);
	await new Promise(requestAnimationFrame);
	const at = (col) => table.querySelector(`td[data-row="0"][data-col="${col}"]`);
	const state = () => [at(2).classList.contains('runs'), at(2).classList.contains('wraps'), at(2).textContent];
	const states = [state()];
	for (const text of ['100', '']) {
		setCellText(at(1), text);
		states.push(state());
	}
	setCellText(at(2), 'Manager of the warehouse');
	states.push(state());
	return states;
}""", aligned(RIGHT))
        self.assertEqual(states, [[True, False, 'Head of the department'], [False, True, 'Head of the department'],
                                  [True, False, 'Head of the department'], [True, False, 'Manager of the warehouse']])

    def test_a_text_going_on_over_frozen_cells_is_not_covered_by_them(self):
        """A frozen cell has a ground of its own, to cover what scrolls under it: an empty one hid the middle of a heading
        that began before it."""
        page = self.start({'tabs': [tab()]})
        columns = {'cols': {'sizes': [{'at': at, 'size': 70} for at in range(5)]}, 'freeze': {'col': 3}}
        text = {'row': 0, 'col': 0, 'value': LONG[:60]}
        self.assertEqual(page.evaluate(SEEN, {'cells': [{**text, 'acrossCols': 4}], **columns}), [0] * 5, 'across')
        self.assertEqual(page.evaluate(SEEN, {'cells': [text], **columns})[:4], [0] * 4, 'run on')
        back = {'row': 0, 'col': 2, 'value': LONG[:28], 'alignHorz': RIGHT}
        self.assertEqual(page.evaluate(SEEN, {'cells': [back], **columns})[1:3], [2, 2], 'run back')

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


# A sheet drawn in a frame of its own (drawSheet's `frame`): what the frame shows of it is drawn (fillSheet).
FRAMED = """
	const { drawSheet, fillSheet, sheetGrid } = await import('/pub/src/spreadsheet/sheet.js');
	const { CellSelection } = await import('/pub/src/spreadsheet/selection.js');
	const frame = document.createElement('div');
	frame.style.cssText = 'width: 400px; height: 300px; overflow: auto';
	document.body.append(frame);
	const table = drawSheet(sheet, { gridLines: true, labels: true, onCell: () => {}, frame });
	frame.append(table);
	const drawn = () => [...table.querySelectorAll('tbody tr:not(.spacer)')]
		.map((line) => Number(line.querySelector('th.label').dataset.row));
"""

GROWN = """async (sheet) => {""" + FRAMED + """
	const cells = () => table.querySelectorAll('td').length;
	const grew = fillSheet(table, 0);
	const shown = cells();
	// Its tab hidden: the frame reads nothing wide and nothing high, as the spreadsheet's observer hands it on
	// (spreadsheet.js, fill).
	frame.hidden = true;
	const grewHidden = fillSheet(table, 0);
	const hidden = cells();
	frame.hidden = false;
	const grewShown = fillSheet(table, 0);
	return { grew, shown, grewHidden, hidden, grewShown, again: cells() };
}"""

# A report of thousands of rows, a figure in the first column of each — the row's number.
LONG_REPORT = {'cells': [{'row': row, 'col': 0, 'value': str(row)} for row in range(3000)]
               + [{'row': 2500, 'col': 1, 'value': 'needle'}], 'cols': COLS}

SCROLLED = """async (sheet) => {""" + FRAMED + """
	fillSheet(table, 0.5);
	const first = drawn();
	frame.scrollTop = 30000;
	fillSheet(table, 0.5);
	const scrolled = drawn();
	return { first: [first[0], first.length], scrolled: [scrolled[0], scrolled.length], high: table.offsetHeight,
		seen: scrolled.includes(Math.floor(30000 / 15)) };
}"""

# Scrolled far past the rows drawn, down and back up, and nothing drawn there yet: where those drawn stand in the frame.
HELD = """async (sheet) => {""" + FRAMED + """
	fillSheet(table, 0.5);
	const stand = (scrollTop) => {
		frame.scrollTop = scrollTop;
		const lines = [...table.querySelectorAll('tbody tr:not(.spacer)')].map((line) => line.getBoundingClientRect());
		const seen = frame.getBoundingClientRect();
		return { above: Math.round(lines[0].top - seen.top - table.tHead.offsetHeight),
			below: Math.round(seen.top + frame.clientHeight - lines[lines.length - 1].bottom) };
	};
	const down = stand(30000);
	fillSheet(table, 0.5);
	const drawnThere = stand(30000);
	return { down, drawnThere, up: stand(0) };
}"""

MARKED = """async (sheet) => {""" + FRAMED + """
	fillSheet(table, 0);
	const summary = document.createElement('div');
	const selection = new CellSelection(frame, summary);
	selection.attach(table);
	selection.selectAll();
	const sum = summary.textContent;
	frame.scrollTop = 20000;
	if (fillSheet(table, 0.5))
		selection.mark();
	const cells = [...table.querySelectorAll('tbody td[data-row]')];
	return { sum, marked: cells.length > 0 && cells.every((cell) => cell.classList.contains('selected')) };
}"""

FOUND = """async (sheet) => {""" + FRAMED + """
	fillSheet(table, 0);
	const selection = new CellSelection(frame, document.createElement('div'));
	selection.attach(table);
	const before = drawn().includes(2500);
	const found = selection.find({ pattern: /needle/, down: true });
	const cell = selection.current;
	const box = cell?.getBoundingClientRect(), view = frame.getBoundingClientRect();
	return { before, found, row: cell?.dataset.row, col: cell?.dataset.col,
		seen: box !== undefined && box.top >= view.top && box.bottom <= view.bottom };
}"""



class ASheetFilledOut(PageTest):
    def test_hidden_it_does_not_grow_and_shown_again_it_is_as_it_was(self):
        # The home page's reports grew by a column and a row each time a document was opened over them and closed:
        # ten times, and they took seconds to be shown again (2026-12-08).
        page = self.start({'tabs': [tab()]})
        grown = page.evaluate(GROWN, sheet({}))
        self.assertTrue(grown['grew'])
        self.assertFalse(grown['grewHidden'])
        self.assertEqual(grown['hidden'], grown['shown'])
        self.assertFalse(grown['grewShown'])
        self.assertEqual(grown['again'], grown['shown'])


class ASheetInAFrame(PageTest):
    """Only the rows its frame shows are drawn, and those it is scrolled to as it is: a report of thousands of rows drawn
    whole took seconds to be shown and most of a second a scroll (sheet.js, fillSheet; 2026-12-11). What reads the sheet
    reads it whole."""

    def test_only_the_rows_it_shows_are_drawn_and_those_it_is_scrolled_to(self):
        page = self.start({'tabs': [tab()]})
        scrolled = page.evaluate(SCROLLED, LONG_REPORT)
        self.assertEqual(scrolled['first'][0], 0)
        self.assertLess(scrolled['first'][1], 60)
        self.assertLess(scrolled['scrolled'][1], 100)
        self.assertGreater(scrolled['scrolled'][0], 1500)
        self.assertTrue(scrolled['seen'])
        self.assertGreater(scrolled['high'], 3000 * 15)

    def test_scrolled_past_the_rows_drawn_it_shows_them_and_no_blank_paper(self):
        # The screen scrolls before the page draws: a report scrolled fast flashed white (sheet.js, holdRows; 2026-12-27).
        page = self.start({'tabs': [tab()]})
        held = page.evaluate(HELD, LONG_REPORT)
        for place in ('down', 'drawnThere', 'up'):
            self.assertLessEqual(held[place]['above'], 0, place)
            self.assertLessEqual(held[place]['below'], 0, place)
        self.assertEqual(held['down']['below'], 0)
        self.assertEqual(held['up']['above'], 0)

    def test_taken_whole_its_rows_not_drawn_are_summed_and_those_scrolled_to_marked(self):
        page = self.start({'tabs': [tab()]})
        marked = page.evaluate(MARKED, LONG_REPORT)
        self.assertIn(str(sum(range(3000))), marked['sum'])
        self.assertTrue(marked['marked'])

    def test_a_text_found_in_a_row_not_drawn_is_brought_into_view(self):
        page = self.start({'tabs': [tab()]})
        found = page.evaluate(FOUND, LONG_REPORT)
        self.assertFalse(found['before'])
        self.assertTrue(found['found'])
        self.assertEqual((found['row'], found['col']), ('2500', '1'))
        self.assertTrue(found['seen'])




JOINED = """async ([sheet, part]) => {
	const { joinSheet } = await import('/pub/src/spreadsheet/sheet.js');
	return joinSheet(sheet, part);
}"""

JOINED_THRICE = """async ([first, second, third]) => {
	const { joinSheet } = await import('/pub/src/spreadsheet/sheet.js');
	const twice = joinSheet(first, second);
	const thrice = joinSheet(twice, third);
	return { kept: thrice.cells[0] === twice.cells[0] && thrice.cells[1] === twice.cells[1], cells: thrice.cells };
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

    def test_the_cells_joined_before_a_part_are_kept_as_they_are(self):
        """The sheet joined so far has its looks taken in already: a part joined to it takes its own in, and the cells
        before it are the same ones — each part made every cell before it again, seconds for a report of a hundred parts
        (2026-12-11)."""
        first = {'styles': [{'fit': CLIP}], 'cells': [{'row': 0, 'col': 0, 'value': 'a', 'style': 0}], 'cols': COLS}
        second = {'styles': [{'fit': WRAP}], 'cells': [{'row': 1, 'col': 0, 'value': 'b', 'style': 0}], 'cols': COLS}
        third = {'styles': [{'fit': MASK}], 'cells': [{'row': 2, 'col': 0, 'value': 'c', 'style': 0}], 'cols': COLS}
        page = self.start({'tabs': [tab()]})
        joined = page.evaluate(JOINED_THRICE, [first, second, third])
        self.assertTrue(joined['kept'])
        self.assertEqual(joined['cells'], [{'row': 0, 'col': 0, 'value': 'a', 'fit': CLIP},
                                           {'row': 1, 'col': 0, 'value': 'b', 'fit': WRAP},
                                           {'row': 2, 'col': 0, 'value': 'c', 'fit': MASK}])


class AReportNotComposed(PageTest):
    """Why a report was not composed stands over its sheet, where the wheel turns - in no window - until it is composed again
    (Max, 2026-12-29)."""
    SAID = """() => { const plate = document.querySelector('oes-spreadsheet .compose-state');
        return plate.hidden ? null : { text: plate.textContent, error: plate.classList.contains('error'),
            wheel: plate.querySelector('wa-spinner') !== null }; }"""

    def says(self, **state):
        """The box says this of its sheet from now on, and the page has drawn it."""
        self.page.evaluate("""(said) => { const state = window.fake.tab().controls[0].State;
            delete state.Error; Object.assign(state, said); window.fake.push(); }""", state)
        self.page.wait_for_timeout(200)
        return self.page.evaluate(self.SAID)

    def test_why_is_said_in_place_of_the_wheel(self):
        page = self.start({'tabs': [sheet_tab()]})
        self.assertIsNone(page.evaluate(self.SAID))
        self.assertEqual(self.says(ComposeState=1), {'text': 'Composing...', 'error': False, 'wheel': True})
        self.assertEqual(self.says(ComposeState=3, Error='No stock\nat all'), {'text': 'No stock\nat all', 'error': True, 'wheel': False})
        self.assertEqual(self.says(ComposeState=3, Error='No price'), {'text': 'No price', 'error': True, 'wheel': False})
        self.assertIn('0', page.locator('oes-spreadsheet .sheet-host').inner_text(), 'the sheet before it stays')
        self.assertEqual(page.locator('wa-dialog').count(), 0)
        self.assertEqual(self.says(ComposeState=1), {'text': 'Composing...', 'error': False, 'wheel': True})
        self.assertIsNone(self.says(ComposeState=0))


class ALongSheetOnItsWay(PageTest):
    """A report of thousands of rows is read a part after another: its first rows are there as soon as they come, to look at and
    to scroll, and all of it in their place once it is here (Max, 2026-12-28: how the page takes a large report)."""
    ROWS = 2500
    # What it is like as its first rows come: how much was asked of the server by then, how long the frame is, what is said.
    WATCHED = """new MutationObserver(() => { const frame = document.querySelector('oes-spreadsheet > .sheet-host[hidden] + .sheet-host');
        const said = document.querySelector('oes-spreadsheet .compose-state')?.textContent;
        if (frame === null || window.came !== undefined || !said?.includes('200'))
            return;
        window.came = { asked: window.fake.reads().map((one) => [one.Anchor, one.Count]), long: frame.scrollHeight, said,
            shown: frame.textContent.slice(0, 60) };
        if (window.scrollsTo)
            frame.scrollTop = window.scrollsTo; }).observe(document, { childList: true, subtree: true, characterData: true, attributes: true });"""

    def show(self, scrolls_to=0):
        sheet = {'cells': [{'row': row, 'col': 0, 'value': f'Row {row + 1}'} for row in range(self.ROWS)]}
        page = self.start({'tabs': [sheet_tab(sheet)], 'fetchLatency': 300},
                          before=lambda page: page.add_init_script(f'window.scrollsTo = {scrolls_to}; {self.WATCHED}'))
        page.wait_for_function("window.came !== undefined && document.querySelector('oes-spreadsheet > .sheet-host[hidden]') === null", timeout=9000)
        page.wait_for_timeout(150)
        self.frame = page.locator('oes-spreadsheet .sheet-host')

    def test_its_first_rows_are_there_before_the_last(self):
        self.show()
        came = self.page.evaluate('window.came')
        self.assertEqual(came['asked'][0], [0, 200])
        self.assertLess(len(came['asked']), len(self.page.evaluate('window.fake.reads()')))
        self.assertIn('Row 1', came['shown'])
        self.assertIn(str(self.ROWS), came['said'])
        # As long as the whole sheet from the start: the scrollbar does not jump as the rest lands.
        self.assertAlmostEqual(self.frame.evaluate('(one) => one.scrollHeight'), came['long'], delta=came['long'] * 0.1)
        self.assertEqual(self.frame.count(), 1)

    def test_where_it_was_scrolled_to_it_stays_and_the_last_row_is_there(self):
        self.show(scrolls_to=900)
        self.assertAlmostEqual(self.frame.evaluate('(one) => one.scrollTop'), 900, delta=20)
        self.frame.evaluate('(one) => { one.scrollTop = one.scrollHeight; }')
        self.page.get_by_text(f'Row {self.ROWS}', exact=True).wait_for()

    def test_what_is_done_with_a_sheet_is_done_with_the_whole_one(self):
        self.show()
        self.frame.focus()
        self.page.keyboard.press('Control+A')
        self.assertIn(str(self.ROWS), self.page.locator('.selection-summary').inner_text())


# A report of more cells than a call takes arguments — Chrome's, about 124 000.
DRAWN_WHOLE = """async ([rows, cols]) => {
	const { drawSheet } = await import('/pub/src/spreadsheet/sheet.js');
	const cells = [];
	for (let row = 0; row < rows; row++) {
		for (let col = 0; col < cols; col++)
			cells.push({ row, col, value: String(row * cols + col) });
	}
	const table = drawSheet({ cells }, { gridLines: true, labels: false, onCell: () => {} });
	return { rows: table.querySelectorAll('tbody tr:not(.spacer)').length,
		last: table.querySelector(`td[data-row="${rows - 1}"][data-col="${cols - 1}"]`)?.textContent ?? null };
}"""


class ALargeSheet(PageTest):
    def test_more_cells_than_a_call_takes_arguments_are_drawn(self):
        """Its end counted by spreading every cell into Math.max threw (RangeError): nothing was drawn, and the sheet
        stood under its word that it composes for good (2026-12-11). With no frame — paper — every row is drawn."""
        page = self.start({'tabs': [tab()]})
        drawn = page.evaluate(DRAWN_WHOLE, [13000, 10])
        self.assertEqual(drawn['rows'], 13000)
        self.assertEqual(drawn['last'], '129999')


# An SVG 4 x 2 as base64 - the picture's bytes as a JSON door hands them over (sheet.js, bytesOf).
DIAGRAM = ('PHN2ZyB4bWxucz0iaHR0cDovL3d3dy53My5vcmcvMjAwMC9zdmciIHdpZHRoPSI0IiBoZWlnaHQ9IjIiPjxyZWN0IHdpZHRoPSI0IiBo'
           'ZWlnaHQ9IjIiIGZpbGw9InJlZCIvPjwvc3ZnPg==')

DRAWN = """async (sheet) => {
	const { drawSheet } = await import('/pub/src/spreadsheet/sheet.js');
	const { Pictures } = await import('/pub/src/protocol/pictures.js');
	// …a picture's bytes drawn from the URL the page makes of them (Pictures.url), as a sheet's control draws them
	const pictures = new Pictures(null);
	const table = drawSheet(sheet, { gridLines: true, labels: false, onCell: () => {}, picture: (bytes) => pictures.url(bytes) });
	document.body.append(table);
	await new Promise(requestAnimationFrame);
	await new Promise(requestAnimationFrame);
	const box = table.querySelector('.drawing');
	if (box === null)
		return null;
	const cell = box.closest('td');
	const place = box.getBoundingClientRect(), from = cell.getBoundingClientRect();
	return { row: cell.dataset.row, col: cell.dataset.col, fit: box.style.objectFit, tag: box.tagName.toLowerCase(),
		line: box.style.borderTopStyle, lineWidth: box.style.borderTopWidth,
		left: Math.round(place.left - from.left), top: Math.round(place.top - from.top),
		width: Math.round(place.width), height: Math.round(place.height),
		rows: table.querySelectorAll('tbody tr:not(.spacer)').length,
		// …where each row starts, down from the cell's corner: the first is taller by the sheet's top line (linesOf)
		rowTops: [...table.querySelectorAll('tbody tr:not(.spacer)')].map((line) => Math.round(line.getBoundingClientRect().top - from.top)) };
}"""


class ASheetDrawing(PageTest):
    """A drawing over the cells (ibSpreadsheetDrawingDescription): a box placed from its top left corner's cell and
    offsets, as wide and as high as its corners say, over the cells after it - what it shows by its type."""

    def drawn(self, drawing, cells=None):
        node = {'cells': cells or [{'row': row, 'col': 0, 'value': str(row)} for row in range(5)], 'cols': COLS,
                'drawings': [drawing]}
        page = self.start({'tabs': [tab()]})
        return page.evaluate(DRAWN, node)

    def test_it_stands_on_its_corners(self):
        placed = self.drawn({'from': {'row': 1, 'col': 0, 'colOffset': 10, 'rowOffset': 5},
                             'to': {'row': 3, 'col': 2}, 'content': {'size': 1, 'picture': DIAGRAM}})
        self.assertEqual((placed['row'], placed['col']), ('1', '0'))
        self.assertEqual(placed['fit'], 'contain')
        self.assertEqual(placed['left'], 10)
        self.assertEqual(placed['top'], 5)
        self.assertEqual(placed['width'], 130)      # two columns of 70 less the offset
        self.assertEqual(placed['height'], 25)      # two rows of 15 less the offset

    def test_under_a_merged_cell_it_is_placed_from_the_cell_over_it(self):
        cells = [{'row': 0, 'col': 0, 'value': 'title', 'rowSpan': 2, 'colSpan': 2}, {'row': 0, 'col': 1, 'colSpan': 0},
                 {'row': 1, 'col': 0, 'rowSpan': 0}, {'row': 1, 'col': 1, 'rowSpan': 0, 'colSpan': 0},
                 {'row': 3, 'col': 0, 'value': 'end'}]
        placed = self.drawn({'from': {'row': 1, 'col': 1}, 'to': {'row': 3, 'col': 3}, 'content': {'picture': DIAGRAM}},
                            cells)
        self.assertEqual((placed['row'], placed['col']), ('0', '0'))
        self.assertEqual(placed['left'], 70)
        self.assertEqual(placed['top'], placed['rowTops'][1])   # where its corner's row starts
        self.assertEqual(placed['fit'], 'fill')

    def test_below_the_last_cell_the_sheet_runs_on_to_its_corner(self):
        placed = self.drawn({'from': {'row': 6, 'col': 0}, 'to': {'row': 9, 'col': 1}, 'content': {'picture': DIAGRAM}})
        self.assertEqual(placed['rows'], 9)         # five rows of cells, and on to the box's last
        self.assertEqual((placed['row'], placed['height']), ('6', 45))

    def test_a_drawing_with_a_box_of_its_own_fills_the_place_whole(self):
        # An SVG that says its box (viewBox) keeps its sides wherever it is put, a PNG does not, nor the server's paper.
        svg = '<svg xmlns="http://www.w3.org/2000/svg" width="4" height="2" viewBox="0 0 4 2"><rect width="4" height="2" fill="red"/></svg>'
        self.drawn({'from': {'row': 0, 'col': 0}, 'to': {'row': 5, 'col': 1},
                    'content': {'picture': base64.b64encode(svg.encode()).decode()}})
        self.page.wait_for_timeout(100)
        shot = base64.b64encode(self.page.locator('.drawing').screenshot()).decode()
        # 70 wide and 75 high: with its sides kept, the drawing would stand 35 high in the middle.
        self.assertEqual(self.page.evaluate("""async (png) => {
            const image = await createImageBitmap(await (await fetch('data:image/png;base64,' + png)).blob());
            const canvas = new OffscreenCanvas(image.width, image.height).getContext('2d');
            canvas.drawImage(image, 0, 0);
            return [4, 37, 70].map((down) => [...canvas.getImageData(35, down, 1, 1).data].slice(0, 3).join());
        }""", shot), ['255,0,0'] * 3)

    def test_a_box_with_no_bytes_and_no_line_is_not_drawn(self):
        self.assertIsNone(self.drawn({'from': {'row': 0, 'col': 0}, 'to': {'row': 1, 'col': 1}}))

    def test_the_line_round_it_is_inside_its_box(self):
        placed = self.drawn({'from': {'row': 1, 'col': 0}, 'to': {'row': 3, 'col': 2}, 'content': {'picture': DIAGRAM},
                             'border': {'style': 101, 'width': 2, 'colour': '255,0,0'}})
        self.assertEqual(placed['tag'], 'img')
        self.assertEqual((placed['line'], placed['lineWidth']), ('dotted', '2px'))
        self.assertEqual((placed['width'], placed['height']), (140, 30))   # the box, the line inside it

    def line_of(self, drawing):
        node = {'cells': [{'row': row, 'col': 0, 'value': str(row)} for row in range(5)], 'cols': COLS, 'drawings': [drawing]}
        page = self.start({'tabs': [tab()]})
        page.evaluate(DRAWN, node)
        return page.locator('.drawing > svg > line').first.evaluate(
            "(line) => Object.fromEntries([...line.attributes].map((one) => [one.name, one.value]))")

    def test_a_line_goes_from_corner_to_corner_in_the_box_s_pen(self):
        box = {'from': {'row': 1, 'col': 0}, 'to': {'row': 3, 'col': 2}, 'type': 1}
        down = self.line_of({**box, 'content': {}, 'border': {'style': 100, 'width': 2, 'colour': '255,0,0'}})
        self.assertEqual((down['y1'], down['y2'], down['stroke-width']), ('0', '100%', '2'))
        self.assertNotIn('stroke-dasharray', down)
        rising = self.line_of({**box, 'content': {'rising': True}, 'border': {'style': 103, 'width': 1, 'colour': '0,0,0'}})
        self.assertEqual((rising['y1'], rising['y2'], rising['stroke-dasharray']), ('100%', '0', '4 3'))

    def test_a_rectangle_has_its_ground_and_no_line_when_it_has_none(self):
        placed = self.drawn({'from': {'row': 1, 'col': 0}, 'to': {'row': 3, 'col': 2}, 'type': 2,
                             'content': {'background': '255,235,156'}})
        self.assertEqual((placed['tag'], placed['line']), ('div', ''))
        self.assertEqual((placed['width'], placed['height']), (140, 30))

    def test_a_box_with_no_bytes_and_a_line_draws_the_line(self):
        placed = self.drawn({'from': {'row': 0, 'col': 0}, 'to': {'row': 1, 'col': 1},
                             'border': {'style': 100, 'width': 1, 'colour': '0,0,0'}})
        self.assertEqual(placed['tag'], 'div')
        self.assertEqual(placed['line'], 'solid')
        self.assertEqual((placed['width'], placed['height']), (70, placed['rowTops'][1]))   # the first cell, its lines in it

    def test_a_type_it_does_not_know_draws_its_box_alone(self):
        placed = self.drawn({'from': {'row': 0, 'col': 0}, 'to': {'row': 1, 'col': 1}, 'type': 7,
                             'content': {'picture': DIAGRAM}, 'border': {'style': 100, 'width': 1, 'colour': '0,0,0'}})
        self.assertEqual(placed['tag'], 'div')
        self.assertEqual(placed['line'], 'solid')


if __name__ == '__main__':
    unittest.main()
