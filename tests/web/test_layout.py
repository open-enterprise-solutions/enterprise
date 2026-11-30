"""A layout, one control whose View says how it lays out. A Grid: every cell one size, as the desktop's grid gives them -
a column's share of the width, not its widest content, and every row as tall as the tallest - an item that does not
stretch keeping its own width in its cell, and the columns counted from the rows when only the rows are given. A
Group: a frame with its caption, named by it to a reader of the screen - which a Box has not. And the label columns the
layouts make (labels.js)."""
import unittest

from harness import PageTest, table

# What a button shows (ibState::ibRepresentation): its caption alone.
TEXT = 1
# A control's Stretch (wxStretch): it fills its box across.
EXPAND = 0x2000
# How a layout lays out (ibProtocol::ibForm::ibProperty::ibLayoutView).
BOX, GRID, GROUP = 0, 2, 3

GRID_SELECTOR = 'oes-layout[view="grid"]'


def placed(control, stretch=EXPAND):
    """A control at its place in the sizer above - its own node says it, as the server writes it."""
    return {**control, 'Proportion': 0, 'Stretch': stretch}


def button(button_id, caption, minimum=None):
    node = {'NodeType': 'Button', 'ControlId': button_id,
            'State': {'Caption': caption, 'Representation': TEXT, 'Visible': True, 'Enabled': True}}
    if minimum is not None:
        node['MinimumSize'] = minimum
    return node


def scenario(captions, tall=None, stretch=EXPAND, cols=2, rows=0):
    grid = {'NodeType': 'Layout', 'View': GRID, 'ControlId': 701, 'Cols': cols, 'Rows': rows, 'NodeChildren': [
        placed(button(710 + place, caption, tall if place == 0 else None), stretch) for place, caption in enumerate(captions)]}
    return {'tabs': [{'title': 'Panel', 'controls': [placed(grid)], 'table': table()}]}


CELLS = "(cells) => cells.map((cell) => { const box = cell.getBoundingClientRect(); return [box.width, box.height]; })"


class AGrid(PageTest):
    def test_gives_every_column_the_same_width_whatever_it_holds(self):
        page = self.start(scenario(['A', 'A caption much longer than the one beside it', 'B', 'C']))
        page.wait_for_selector(f'{GRID_SELECTOR} oes-button')
        columns = page.locator(GRID_SELECTOR).evaluate('(grid) => getComputedStyle(grid).gridTemplateColumns')
        widths = [float(width[:-2]) for width in columns.split()]
        self.assertEqual(len(widths), 2)
        self.assertLess(abs(widths[0] - widths[1]), 1, columns)
        cells = page.locator(f'{GRID_SELECTOR} > [data-control]').evaluate_all(CELLS)
        self.assertLess(abs(cells[0][0] - cells[1][0]), 1, cells)

    def test_gives_every_row_the_tallest_rows_height(self):
        # A button of a taller minimum makes its row taller; the other row is as tall.
        page = self.start(scenario(['A', 'B', 'C', 'D'], tall='0,120'))
        page.wait_for_selector(f'{GRID_SELECTOR} oes-button')
        cells = page.locator(f'{GRID_SELECTOR} > [data-control]').evaluate_all(CELLS)
        heights = [height for _, height in cells]
        self.assertLess(max(heights) - min(heights), 1, heights)

    def test_a_column_is_never_narrower_than_what_it_holds(self):
        # A form too narrow for two of the widest: the wide column takes what it holds, and nothing is drawn over its
        # neighbour.
        # Wider than the narrow form's fold (40rem), narrower than two of the long caption.
        long = 'A caption much longer than the one beside it, and longer still, and longer again, and once more'
        page = self.start(scenario([long, 'OK', 'B', 'C'], stretch=0))
        page.set_viewport_size({'width': 800, 'height': 800})
        page.wait_for_selector(f'{GRID_SELECTOR} oes-button')
        page.wait_for_timeout(300)
        boxes = page.locator(f'{GRID_SELECTOR} oes-button').evaluate_all(
            '(buttons) => buttons.map((b) => { const box = b.getBoundingClientRect(); return [box.left, box.right]; })')
        cells = page.locator(f'{GRID_SELECTOR} > [data-control]').evaluate_all(CELLS)
        self.assertLessEqual(boxes[0][1], boxes[1][0] + 1, ('the long button ends before the next begins', boxes))
        columns = [float(width[:-2]) for width in
                   page.locator(GRID_SELECTOR).evaluate('(grid) => getComputedStyle(grid).gridTemplateColumns').split()]
        self.assertGreaterEqual(columns[0] + 1, cells[0][0], (columns, cells))

    def test_rows_given_keep_their_place_empty_or_not(self):
        page = self.start(scenario(['A', 'B'], cols=2, rows=3))
        page.wait_for_selector(f'{GRID_SELECTOR} oes-button')
        rows = page.locator(GRID_SELECTOR).evaluate('(grid) => getComputedStyle(grid).gridTemplateRows')
        self.assertEqual(len(rows.split()), 3, rows)

    def test_a_shrink_item_keeps_its_own_width_at_the_cells_start(self):
        # Shrink (a place's default): the button as wide as its caption, not its column, as the desktop places it.
        # On the harness's wide page, where a column is far wider than "OK".
        page = self.start(scenario(['OK', 'A caption much longer than the one beside it', 'B', 'C'], stretch=0))
        page.wait_for_selector(f'{GRID_SELECTOR} oes-button')
        grid = page.locator(GRID_SELECTOR).evaluate('(grid) => grid.getBoundingClientRect().left')
        column = page.locator(GRID_SELECTOR).evaluate('(grid) => parseFloat(getComputedStyle(grid).gridTemplateColumns)')
        ok = page.locator(f'{GRID_SELECTOR} oes-button').first.evaluate('(b) => { const box = b.getBoundingClientRect(); return [box.left, box.width]; }')
        self.assertLess(ok[1], column / 2, (ok, column))
        self.assertLess(abs(ok[0] - grid), 1, (ok, grid))

    def test_no_cols_and_rows_given_counts_the_columns_from_the_rows(self):
        page = self.start(scenario(['A', 'B', 'C', 'D', 'E'], cols=0, rows=2))
        page.wait_for_selector(f'{GRID_SELECTOR} oes-button')
        columns = page.locator(GRID_SELECTOR).evaluate('(grid) => getComputedStyle(grid).gridTemplateColumns')
        self.assertEqual(len(columns.split()), 3, columns)


class AGroup(PageTest):
    def test_a_group_draws_its_legend_and_a_box_does_not(self):
        group = {'NodeType': 'Layout', 'View': GROUP, 'ControlId': 801, 'Orient': 8, 'State': {'Title': 'Totals'},
                 'NodeChildren': [placed(button(810, 'A'))]}
        box = {'NodeType': 'Layout', 'View': BOX, 'ControlId': 802, 'Orient': 8, 'State': {'Title': 'Totals'},
               'NodeChildren': [placed(button(811, 'B'))]}
        page = self.start({'tabs': [{'title': 'Panel', 'controls': [placed(group), placed(box)], 'table': table()}]})
        page.wait_for_selector('oes-layout[view="group"] oes-button')
        framed = page.locator('oes-layout[view="group"]')
        self.assertEqual(framed.locator('> .legend').inner_text(), 'Totals')
        self.assertEqual(framed.get_attribute('role'), 'group')
        plain = page.locator('oes-layout[view="box"]')
        self.assertEqual(plain.locator('> .legend').count(), 0)
        self.assertIsNone(plain.get_attribute('role'))


# A box's orientation (wxHORIZONTAL, wxVERTICAL).
ROW, COLUMN = 4, 8


def captioned(control_id, caption):
    """A field with its caption on the left, as a document's header has them."""
    return placed({'NodeType': 'Field', 'ControlId': control_id, 'View': 0, 'TitleLocation': 1,
                   'State': {'Caption': caption, 'Text': ''}})


def laid(control_id, orient, *controls, view=BOX, title=None):
    node = {'NodeType': 'Layout', 'View': view, 'ControlId': control_id, 'Orient': orient,
            'NodeChildren': list(controls)}
    if title is not None:
        node['State'] = {'Title': title}
    return placed(node)


# Each field's caption: where it starts, how wide it is drawn, how wide its text is, and where the field's input starts.
CAPTIONS = """(fields) => Object.fromEntries(fields.map((field) => {
    const caption = field.querySelector('.caption');
    const text = document.createRange();
    text.selectNodeContents(caption);
    const drawn = caption.getBoundingClientRect();
    return [field.dataset.control, {left: drawn.left, drawn: drawn.width, text: text.getBoundingClientRect().width,
        input: field.querySelector('wa-input').getBoundingClientRect().left}];
}))"""


class LabelColumns(PageTest):
    """A document's header as forms lay it: fields down the form, two columns side by side in a row, a framed group, two
    rows of two fields. One grid over the whole form, as the thin client's (visualHostClient.cpp, AlignLabels): the first
    of each row, a column's and a group's fields stand in the form's first column, the second in each row in its second;
    a column's fields start at one x, and the fields followed in their rows take one frame, so the next column's labels
    start at one x too."""

    def header(self):
        form = [
            captioned(501, 'No.'),
            captioned(502, 'Counterparty'),
            laid(510, ROW,
                 laid(511, COLUMN, captioned(512, 'Organization'), captioned(513, 'Warehouse')),
                 laid(514, COLUMN, captioned(515, 'Price type'), captioned(516, 'Currency of the settlement, as agreed'))),
            laid(520, COLUMN, captioned(521, 'Responsible person of the document'), captioned(522, 'Note'), view=GROUP,
                 title='Signed'),
            laid(530, ROW, captioned(531, 'Date'), captioned(532, 'The second in a row')),
            laid(540, ROW, captioned(541, 'Amount'), captioned(542, 'VAT')),
        ]
        page = self.start({'tabs': [{'title': 'Form', 'controls': form, 'table': table()}]})
        page.wait_for_selector('oes-field[data-control="542"] wa-input')
        page.wait_for_timeout(100)
        return page.locator('oes-field').evaluate_all(CAPTIONS)

    def assertOneX(self, fields, key, *members):
        for member in members:
            self.assertAlmostEqual(fields[str(member)][key], fields[str(members[0])][key], delta=1,
                                   msg=(key, member, fields))

    def test_the_first_column_runs_through_rows_columns_and_frames(self):
        # The left column of the header, a group's fields inside its frame and the first of each row stand under the
        # form's own fields.
        self.assertOneX(self.header(), 'input', 501, 502, 512, 513, 521, 522, 531, 541)

    def test_the_second_in_a_row_stands_in_the_second_column(self):
        # A column standing second in a row and the second field of each row.
        self.assertOneX(self.header(), 'input', 515, 516, 532, 542)

    def test_the_fields_followed_in_their_rows_take_one_frame(self):
        # …so the labels after them start at one x.
        self.assertOneX(self.header(), 'left', 532, 542)

    def test_a_label_is_never_cut(self):
        for control, field in self.header().items():
            self.assertGreaterEqual(field['drawn'] + 1, field['text'], (control, field))

    def test_a_page_behind_its_tab_stands_in_the_form_s_column_once_shown(self):
        # Behind its tab it has no place on the page; shown, the pass reads it where it stands (pages.js).
        def page_of(control_id, title, *controls):
            return {'NodeType': 'Page', 'ControlId': control_id, 'Orient': COLUMN, 'State': {'Title': title},
                    'NodeChildren': list(controls)}
        notebook = placed({'NodeType': 'Pages', 'ControlId': 900, 'State': {'ActivePage': 901}, 'NodeChildren': [
            page_of(901, 'Main', captioned(611, 'A')),
            page_of(902, 'More', captioned(621, 'A caption on the page behind its tab'))]})
        page = self.start({'tabs': [{'title': 'Form', 'controls': [captioned(601, 'No.'), notebook], 'table': table()}]})
        page.wait_for_selector('oes-field[data-control="611"] wa-input')
        page.locator('wa-tab[panel="902"]').click()
        page.wait_for_selector('oes-field[data-control="621"] wa-input', state='visible')
        page.wait_for_timeout(100)
        self.assertOneX(page.locator('oes-field').evaluate_all(CAPTIONS), 'input', 601, 621)


if __name__ == '__main__':
    unittest.main()
