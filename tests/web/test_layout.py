"""A layout, one control whose Grouping says how it lays out and Accent how it stands out. A Grid: every cell one size, as
the desktop's grid gives them - a column's share of the width, not its widest content, and every row as tall as the
tallest - an item that does not stretch keeping its own width at its cell's start, and the columns
counted from the rows when only the rows are given. A title: drawn whatever the accent, above what the layout holds and
in no cell of a grid, the layout named by it to a reader of the screen - none, none drawn. And the label columns the
layouts make (labels.js)."""
import unittest

from harness import PageTest, table

# What a button shows (ibState::ibRepresentation): its caption alone.
TEXT = 1
# The axes a control takes the room along, as the server decides them (its State's Stretch, wx's numbers): none, the
# width there is, the height, both.
OWN, WIDTH, HEIGHT, ROOM = 0, 4, 8, 12
# What a layout says of its labels (ibProtocol::ibForm::ibProperty::ibThroughAlign).
THROUGH_AUTO, THROUGH_USE = 0, 1
# How a layout lays out (ibProtocol::ibForm::ibLayoutGrouping) and stands out (ibLayoutAccent).
VERTICAL, HORIZONTAL, WRAP, GRID = 0, 1, 2, 3
NONE, WEAK, STRONG, FILL = 0, 1, 2, 3
# Half of the form's gap (Single): kept on each side of a control by the form, a page and a layout that draws something
# round what it holds; a plain layout keeps the whole of it between what it holds (placeChildren, control.js; layout.js).
GAP = 5

GRID_SELECTOR = 'oes-layout[grouping="grid"]'


def placed(control, stretch=OWN):
    """A control at its place in the layout above - the axes it takes there, as the server decides and writes them."""
    return {**control, 'State': {**control.get('State', {}), 'Stretch': stretch}}


def button(button_id, caption, minimum=None):
    node = {'NodeType': 'Button', 'ControlId': button_id,
            'State': {'Caption': caption, 'Representation': TEXT, 'Visible': True, 'Enabled': True}}
    if minimum is not None:
        node['MinimumSize'] = minimum
    return node


def scenario(captions, tall=None, stretch=ROOM, cols=2, rows=0, title=None):
    grid = {'NodeType': 'Layout', 'Grouping': GRID, 'ControlId': 701, 'Cols': cols, 'Rows': rows, 'NodeChildren': [
        placed(button(710 + place, caption, tall if place == 0 else None), stretch)
        for place, caption in enumerate(captions)]}
    if title is not None:
        grid.update({'Accent': STRONG, 'State': {'Title': title}})
    return {'tabs': [{'title': 'Panel', 'controls': [placed(grid, WIDTH)], 'table': table()}]}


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
        page = self.start(scenario([long, 'OK', 'B', 'C'], stretch=OWN))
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

    def test_an_item_that_does_not_stretch_keeps_its_own_width_at_the_cells_start(self):
        # A button's own size (Auto): as wide as its caption, not its column, as the desktop places it. On the harness's
        # wide page, where a column is far wider than "OK".
        page = self.start(scenario(['OK', 'A caption much longer than the one beside it', 'B', 'C'], stretch=OWN))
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


class ATitle(PageTest):
    ACCENTS = (NONE, WEAK, STRONG, FILL)

    def test_is_drawn_whatever_the_accent_above_what_the_layout_holds(self):
        # A plain layout's too, as text alone - as the desktop's box draws it.
        layouts = [laid(800 + accent, VERTICAL, placed(button(810 + accent, 'A')), accent=accent, title=f'Totals {accent}')
                   for accent in self.ACCENTS]
        page = self.start({'tabs': [{'title': 'Panel', 'controls': layouts, 'table': table()}]})
        page.wait_for_selector(f'oes-layout[data-control="{800 + FILL}"] oes-button')
        for accent in self.ACCENTS:
            layout = page.locator(f'oes-layout[data-control="{800 + accent}"]')
            legend = layout.locator('> .legend')
            self.assertEqual(legend.inner_text(), f'Totals {accent}')
            self.assertEqual(layout.get_attribute('role'), 'group')
            bottom = legend.evaluate('(legend) => legend.getBoundingClientRect().bottom')
            top = layout.locator('oes-button').evaluate('(b) => b.getBoundingClientRect().top')
            self.assertGreaterEqual(top + 1, bottom, (accent, top, bottom))

    def test_takes_no_cell_of_a_grid(self):
        page = self.start(scenario(['A', 'B'], title='Totals'))
        page.wait_for_selector(f'{GRID_SELECTOR} oes-button')
        tops = page.locator(f'{GRID_SELECTOR} > [data-control]').evaluate_all(
            '(cells) => cells.map((cell) => cell.getBoundingClientRect().top)')
        self.assertLess(abs(tops[0] - tops[1]), 1, tops)

    def test_none_given_none_is_drawn_nor_named(self):
        page = self.start({'tabs': [{'title': 'Panel', 'controls': [
            laid(801, VERTICAL, placed(button(810, 'A')), accent=STRONG)], 'table': table()}]})
        page.wait_for_selector('oes-layout[data-control="801"] oes-button')
        layout = page.locator('oes-layout[data-control="801"]')
        self.assertEqual(layout.locator('> .legend').evaluate('(legend) => legend.getBoundingClientRect().height'), 0)
        self.assertIsNone(layout.get_attribute('role'))


# A page's orientation (wxVERTICAL).
COLUMN = 8


def captioned(control_id, caption):
    """A field with its caption on the left, as a document's header has them."""
    return placed({'NodeType': 'Field', 'ControlId': control_id, 'View': 0, 'TitleLocation': 1,
                   'State': {'Caption': caption, 'Text': ''}})


def laid(control_id, grouping, *controls, accent=NONE, title=None, through=THROUGH_AUTO, stretch=WIDTH):
    """A layout - by default as the server places one in the form's column: across it, nothing in it taking the height."""
    node = {'NodeType': 'Layout', 'Grouping': grouping, 'Accent': accent, 'ControlId': control_id,
            'ThroughAlign': through, 'NodeChildren': list(controls)}
    if title is not None:
        node['State'] = {'Title': title}
    return placed(node, stretch)


# Each field's caption: where it starts, how wide it is drawn, how wide its text is, where the field's input starts, and
# where the field ends.
CAPTIONS = """(fields) => Object.fromEntries(fields.map((field) => {
    const caption = field.querySelector('.caption');
    const text = document.createRange();
    text.selectNodeContents(caption);
    const drawn = caption.getBoundingClientRect();
    return [field.dataset.control, {left: drawn.left, drawn: drawn.width, text: text.getBoundingClientRect().width,
        input: field.querySelector('wa-input').getBoundingClientRect().left, right: field.getBoundingClientRect().right}];
}))"""


class LabelColumns(PageTest):
    """A document's header as forms lay it: fields down the form, two columns side by side in a row, a framed group, two
    rows of two fields. As the thin client's (labelGrid.cpp, AlignLabels): the labels of fields one under another end at
    one x through the layouts they stand in — a framed group, the first of each row; columns side by side line up each
    their own; the second in a row follows the first, its label its own width."""

    def header(self, through=THROUGH_AUTO):
        form = [
            captioned(501, 'No.'),
            captioned(502, 'Counterparty'),
            laid(510, HORIZONTAL,
                 laid(511, VERTICAL, captioned(512, 'Organization'), captioned(513, 'Warehouse'), through=through,
                      stretch=HEIGHT),
                 laid(514, VERTICAL, captioned(515, 'Price type'), captioned(516, 'Currency of the settlement, as agreed'),
                      stretch=HEIGHT)),
            laid(520, VERTICAL, captioned(521, 'Responsible person of the document'), captioned(522, 'Note'),
                 accent=STRONG, title='Signed'),
            laid(530, HORIZONTAL, captioned(531, 'Date'), captioned(532, 'The second in a row')),
            laid(540, HORIZONTAL, captioned(541, 'Amount'), captioned(542, 'VAT')),
        ]
        page = self.start({'tabs': [{'title': 'Form', 'controls': form, 'table': table()}]})
        page.wait_for_selector('oes-field[data-control="542"] wa-input')
        page.wait_for_timeout(100)
        return page.locator('oes-field').evaluate_all(CAPTIONS)

    def assertOneX(self, fields, key, *members):
        for member in members:
            self.assertAlmostEqual(fields[str(member)][key], fields[str(members[0])][key], delta=1,
                                   msg=(key, member, fields))

    def test_the_form_s_column_runs_through_frames_and_the_first_of_each_row(self):
        # A group's fields inside its frame and the first of each row stand under the form's own fields.
        self.assertOneX(self.header(), 'input', 501, 502, 521, 522, 531, 541)

    def test_columns_side_by_side_line_up_each_their_own(self):
        fields = self.header()
        self.assertOneX(fields, 'input', 512, 513)
        self.assertOneX(fields, 'input', 515, 516)

    def test_a_column_through_aligned_joins_the_form_s(self):
        self.assertOneX(self.header(through=THROUGH_USE), 'input', 501, 502, 512, 513, 521, 522)

    def test_the_second_in_a_row_follows_the_first_its_label_its_own(self):
        # …the row's gap after the first.
        fields = self.header()
        for first, second in ((531, 532), (541, 542)):
            self.assertAlmostEqual(fields[str(second)]['left'] - fields[str(first)]['right'], 2 * GAP, delta=1,
                                   msg=(first, second, fields))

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
            page_of(902, 'More', captioned(621, 'A caption on the page behind its tab'))]}, ROOM)
        page = self.start({'tabs': [{'title': 'Form', 'controls': [captioned(601, 'No.'), notebook], 'table': table()}]})
        page.wait_for_selector('oes-field[data-control="611"] wa-input')
        page.locator('wa-tab[panel="902"]').click()
        page.wait_for_selector('oes-field[data-control="621"] wa-input', state='visible')
        page.wait_for_timeout(100)
        self.assertOneX(page.locator('oes-field').evaluate_all(CAPTIONS), 'input', 601, 621)


GROW = "(layout) => layout.style.getPropertyValue('--oes-place-grow')"


class AStretch(PageTest):
    """What a control takes of the room is the server's, the page reads it (its State's Stretch; the rule is
    ibValueFrame::GetStretch, its cases in test_formLayout.cpp): a row of columns of fields across the form, which is no
    room it takes down the form - and the height there is, where a field in it takes the height."""

    def row_of_columns(self, row, field):
        columns = laid(510, HORIZONTAL, laid(511, VERTICAL, placed(captioned(512, 'Organization'), field), stretch=HEIGHT),
                       laid(514, VERTICAL, captioned(515, 'Price type'), stretch=HEIGHT), stretch=row)
        page = self.start({'tabs': [{'title': 'Form', 'controls': [columns], 'table': table()}]})
        page.wait_for_selector('oes-field[data-control="515"] wa-input')
        return page.locator('oes-layout[data-control="510"]').evaluate(GROW)

    def test_a_row_of_columns_of_fields_takes_no_height_of_the_form(self):
        self.assertEqual(self.row_of_columns(WIDTH, OWN), '0')

    def test_a_row_takes_the_height_there_is_where_a_field_in_it_does(self):
        self.assertEqual(self.row_of_columns(ROOM, HEIGHT), '1000')


HEIGHTS = "(controls) => controls.map((control) => control.getBoundingClientRect().height)"
PLACES = """(controls) => controls.map((control) => {
    const box = control.getBoundingClientRect(); return [box.left, box.top, box.right, box.bottom]; })"""


class ASash(PageTest):
    """Between two controls that have a share of the room (State's Share) stands a sash, in the gap between them: dragged, the
    one gains what the other loses, and the server is told both shares - with the next call, as a column's width is."""

    def shared(self, share=1000, table_share=1000, least=None, between=(), orient=COLUMN):
        # A group that takes the room both ways, and the form's table after it.
        node = laid(510, VERTICAL, captioned(511, 'Organization'), stretch=ROOM, accent=STRONG)
        node['State']['Share'] = share
        if least is not None:
            node['NodeChildren'].append(placed(button(512, 'A', f'0,{least}')))
        page = self.start({'tabs': [{'title': 'Form', 'controls': [node, *between],
                                     'node': {'Orient': orient}, 'table': table(share=table_share)}]})
        page.wait_for_selector('oes-table .tabulator-row')
        page.wait_for_timeout(100)
        self.pair = page.locator('oes-layout[data-control="510"], oes-table')
        self.sash = page.locator('oes-clientform .content > .sash')
        return page

    def drag(self, dx, dy):
        box = self.sash.bounding_box()
        x, y = box['x'] + box['width'] / 2, box['y'] + box['height'] / 2
        self.page.mouse.move(x, y)
        self.page.mouse.down()
        self.page.mouse.move(x + dx, y + dy, steps=5)
        self.page.mouse.up()

    def test_the_room_is_shared_evenly_whatever_each_holds(self):
        self.shared()
        group, rows = self.pair.evaluate_all(HEIGHTS)
        self.assertLess(abs(group - rows), 2, (group, rows))

    def test_it_stands_in_the_gap_and_moves_nothing(self):
        self.shared()
        group, rows = self.pair.evaluate_all(PLACES)
        self.assertLess(abs(rows[1] - group[3] - 2 * GAP), 1, (group, rows))
        sash = self.sash.bounding_box()
        self.assertLess(abs(sash['y'] - group[3]), 1, (group, sash))
        self.assertLess(abs(sash['height'] - 2 * GAP), 1, sash)

    def test_dragged_the_one_gains_what_the_other_loses(self):
        self.shared()
        before = self.pair.evaluate_all(HEIGHTS)
        self.drag(0, 80)
        after = self.pair.evaluate_all(HEIGHTS)
        self.assertLess(abs(after[0] - before[0] - 80), 2, (before, after))
        self.assertLess(abs(after[1] - before[1] + 80), 2, (before, after))

    def test_the_server_is_told_both_shares_their_sum_kept(self):
        page = self.shared()
        self.drag(0, 80)
        self.assertEqual(self.sent(15), [], 'it waits for the next call')
        page.locator('oes-table .tabulator-row').nth(1).dblclick()
        page.wait_for_timeout(200)
        said = page.evaluate('window.fake.calls.flatMap((call) => call.params.Pending ?? []).filter((one) => one.Event === 15)')
        self.assertEqual([one['Control'] for one in said], [510, 1], said)
        shares = [one['Args']['Share'] for one in said]
        self.assertEqual(sum(shares), 2000, shares)
        self.assertGreater(shares[0], 1100, shares)

    def test_the_shares_the_server_says_are_how_it_opens(self):
        self.shared(share=1500, table_share=500)
        group, rows = self.pair.evaluate_all(HEIGHTS)
        self.assertGreater(group, 1.5 * rows, (group, rows))

    def test_neither_is_made_smaller_than_what_it_holds(self):
        self.shared(least=200)
        self.drag(0, -400)
        group, rows = self.pair.evaluate_all(HEIGHTS)
        self.assertGreaterEqual(group, 200)
        self.assertLess(abs(self.sash.bounding_box()['y'] - self.pair.evaluate_all(PLACES)[0][3]), 1)
        # ...and the table keeps its rows' room at the other end.
        self.drag(0, 600)
        self.assertGreater(self.pair.evaluate_all(HEIGHTS)[1], 88)   # 5.5rem, its frame's least

    def three(self, *shares, least=0):
        # Three groups that take the room both ways, the second with something tall in it; the form's table has none.
        panes = [laid(530 + place, VERTICAL, captioned(540 + place, 'A'),
                      *([placed(button(550, 'B', f'0,{least}'))] if place == 1 and least else []), stretch=ROOM, accent=STRONG)
                 for place in range(3)]
        for pane, share in zip(panes, shares):
            pane['State']['Share'] = share
        page = self.start({'tabs': [{'title': 'Form', 'controls': [laid(520, HORIZONTAL if least == 0 else VERTICAL, *panes, stretch=ROOM)],
                                     'table': table(share=0, node={'MaximumSize': '-1,90'})}]})
        page.wait_for_selector('oes-table .tabulator-row')
        page.wait_for_timeout(100)
        self.pair = page.locator('oes-layout[data-control="520"] > oes-layout')
        self.sash = page.locator('oes-layout[data-control="520"] > .sash').last
        return page

    def test_what_is_not_beside_it_stays_as_it_is(self):
        # The second stands at its least, with more room than its share: the shares are what the rooms are as the sash is
        # taken, and the first is not moved (2026-12-28).
        self.three(1000, 100, 1000, least=160)
        first, second, third = self.pair.evaluate_all(HEIGHTS)
        self.drag(0, 40)
        after = self.pair.evaluate_all(HEIGHTS)
        self.assertLess(abs(after[0] - first), 2, (first, after))
        self.assertLess(abs(after[1] - second - 40), 2, (second, after))
        self.assertLess(abs(after[2] - third + 40), 2, (third, after))

    def test_dragged_against_one_at_its_least_nothing_moves(self):
        self.three(1000, 100, 1000, least=160)
        before = self.pair.evaluate_all(HEIGHTS)
        self.drag(0, -60)
        after = self.pair.evaluate_all(HEIGHTS)
        self.assertLess(max(abs(one - other) for one, other in zip(before, after)), 2, (before, after))

    def test_the_share_of_each_there_is_told(self):
        page = self.three(1000, 1000, 1000)
        self.drag(50, 0)
        page.locator('oes-table .tabulator-row').nth(1).dblclick()
        page.wait_for_timeout(200)
        said = page.evaluate('window.fake.calls.flatMap((call) => call.params.Pending ?? []).filter((one) => one.Event === 15)')
        self.assertEqual([one['Control'] for one in said], [530, 531, 532], said)
        self.assertEqual(sum(one['Args']['Share'] for one in said), 3000, said)

    def test_what_stands_between_the_two_stays_with_the_second(self):
        page = self.shared(between=[placed(button(520, 'Fill'))])
        self.drag(0, 60)
        self.assertEqual(self.sash.count(), 1)
        between = page.locator('oes-button[data-control="520"]').bounding_box()
        group, rows = self.pair.evaluate_all(PLACES)
        self.assertGreaterEqual(between['y'], group[3])
        self.assertLessEqual(between['y'] + between['height'], rows[1])

    def test_side_by_side_it_is_dragged_across(self):
        self.shared(orient=4)
        before = self.pair.evaluate_all(PLACES)
        self.drag(120, 0)
        after = self.pair.evaluate_all(PLACES)
        self.assertLess(abs(after[0][2] - before[0][2] - 120), 2, (before, after))
        self.assertLess(abs(after[1][2] - before[1][2]), 1, (before, after))

    def test_one_alone_has_none(self):
        self.start({'tabs': [{'title': 'Form', 'controls': [captioned(601, 'No.')], 'table': table()}]})
        self.page.wait_for_selector('oes-table .tabulator-row')
        self.assertEqual(self.page.locator('oes-clientform .content > .sash').count(), 0)

    def test_on_a_narrow_screen_there_is_nothing_to_share_out(self):
        page = self.shared()
        page.set_viewport_size({'width': 500, 'height': 800})
        page.wait_for_timeout(200)
        self.assertFalse(self.sash.is_visible())


class ARow(PageTest):
    """What stands side by side: single lines by their middle, plain columns by the gap the row asks."""

    def boxes(self, items, spacing=0):
        row = {'NodeType': 'Layout', 'Grouping': HORIZONTAL, 'ControlId': 801, 'HorizontalSpacing': spacing,
               'NodeChildren': [placed(item) for item in items]}
        page = self.start({'tabs': [{'title': 'Panel', 'controls': [placed(row, WIDTH)], 'table': table()}]})
        page.wait_for_selector('[data-control="801"] > [data-control]:not([hidden])')
        return page.locator('[data-control="801"] > [data-control]').evaluate_all(
            '(items) => items.map((item) => { const box = item.getBoundingClientRect();'
            ' return [box.left, box.right, box.top, box.bottom]; })')

    def test_single_lines_are_lined_up_by_their_middle(self):
        # Two buttons, one much taller: the lower one stands at its middle, not at its top.
        tall, low = self.boxes([button(810, 'A', '0,90'), button(811, 'B')])
        self.assertLess(abs((tall[2] + tall[3]) - (low[2] + low[3])) / 2, 1, (tall, low))

    def test_beside_a_column_each_stands_at_the_top(self):
        column = {'NodeType': 'Layout', 'Grouping': VERTICAL, 'ControlId': 812,
                  'NodeChildren': [placed(button(813, 'A', '0,60')), placed(button(814, 'B', '0,60'))]}
        beside, single = self.boxes([column, button(815, 'C')])
        self.assertLess(single[2] - beside[2], 2 * GAP + 1, (beside, single))

    def columns(self, at=820):
        # Two plain columns, a button in each.
        return [{'NodeType': 'Layout', 'Grouping': VERTICAL, 'ControlId': at + place,
                 'NodeChildren': [placed(button(at + 10 + place, 'A'))]} for place in range(2)]

    def test_plain_columns_stand_as_far_apart_as_the_row_says(self):
        # Between what is in them, less than the form's gap as well as more; the outer edge does not move. A row for each
        # spacing: Auto, None, Half, Single, Double.
        rows = [placed({'NodeType': 'Layout', 'Grouping': HORIZONTAL, 'ControlId': 900 + spacing,
                        'HorizontalSpacing': spacing, 'NodeChildren': [placed(item) for item in self.columns(1000 + 20 * spacing)]}, WIDTH)
                for spacing in range(5)]
        page = self.start({'tabs': [{'title': 'Panel', 'controls': rows, 'table': table()}]})
        page.wait_for_selector('[data-control="904"] oes-button')
        drawn = [page.locator(f'[data-control="{900 + spacing}"] oes-button').evaluate_all(
            '(items) => items.map((item) => item.getBoundingClientRect()).map((box) => [box.left, box.right])')
            for spacing in range(5)]
        for (first, second), gap in zip(drawn, (2 * GAP, 0, 2 * (GAP // 2), 2 * GAP, 4 * GAP)):
            self.assertLess(abs(second[0] - first[1] - gap), 1, (gap, drawn))
            self.assertLess(abs(first[0] - drawn[0][0][0]), 1, (gap, drawn))

    def test_a_plain_row_that_wraps_keeps_its_gaps_between(self):
        # Two buttons to a line: Half between them, Double between the lines, none at the edges - level with the row over it.
        items = [placed(button(860 + place, 'A', '200,30')) for place in range(3)]
        lines = {'NodeType': 'Layout', 'Grouping': WRAP, 'ControlId': 850, 'HorizontalSpacing': 2, 'VerticalSpacing': 4,
                 'NodeChildren': items}
        page = self.start({'tabs': [{'title': 'Panel', 'controls': [
            placed({'NodeType': 'Layout', 'Grouping': VERTICAL, 'ControlId': 849, 'MaximumSize': '500,-1',
                    'NodeChildren': [placed(button(848, 'B')), placed(lines, WIDTH)]})], 'table': table()}]})
        page.wait_for_selector('[data-control="862"]')
        page.locator('[data-control="850"]').evaluate("(row) => { row.style.width = '450px'; }")
        over, first, second, third = [page.locator(f'[data-control="{item}"]').evaluate(
            '(item) => { const box = item.getBoundingClientRect(); return [box.left, box.right, box.top, box.bottom]; }')
            for item in (848, 860, 861, 862)]
        self.assertLess(abs(first[0] - over[0]), 1, (over, first))
        self.assertLess(abs(second[0] - first[1] - 2 * (GAP // 2)), 1, (first, second))
        self.assertLess(abs(third[0] - first[0]), 1, (first, third))
        self.assertLess(abs(third[2] - first[3] - 4 * GAP), 1, (first, third))

    def test_a_hidden_one_leaves_no_gap(self):
        # The first of a plain row hidden: the next stands at its edge.
        gone = button(840, 'A')
        gone['State']['Visible'] = False
        shown = self.boxes([gone, button(841, 'B')])[1]
        row = self.page.locator('[data-control="801"]').evaluate('(item) => item.getBoundingClientRect().left')
        self.assertLess(abs(shown[0] - row), 1, (row, shown))

    def test_a_group_with_a_ground_of_its_own_keeps_the_gap_inside_it(self):
        painted, plain = self.columns()
        painted['BackgroundColour'] = 'rgb(255, 250, 200)'
        self.boxes([painted, plain])
        left = "(item) => item.getBoundingClientRect().left"
        for column, held, gap in ((820, 830, GAP), (821, 831, 0)):
            inside = self.page.locator(f'[data-control="{held}"]').evaluate(left) - \
                self.page.locator(f'[data-control="{column}"]').evaluate(left)
            self.assertLess(abs(inside - gap), 1, (column, inside))


class ALine(PageTest):
    """A line of a form is one height, whatever stands in it: a flag, a value shown and a text as high as a field, so two
    columns side by side stand line against line."""

    def test_two_columns_stand_line_against_line(self):
        flag = {'NodeType': 'Field', 'ControlId': 701, 'View': 1, 'State': {'Caption': 'Prices include the tax', 'Checked': True}}
        shown = {'NodeType': 'Field', 'ControlId': 702, 'View': 2, 'State': {'Caption': 'Owed', 'Text': '1 200.00'}}
        text = {'NodeType': 'Static', 'ControlId': 703, 'View': 0, 'State': {'Caption': 'A note of one line'}}
        left = [flag, shown, text, captioned(704, 'Discount')]
        right = [captioned(710 + place, f'Field {place}') for place in range(4)]
        page = self.start({'tabs': [{'title': 'Form', 'controls': [laid(700, HORIZONTAL, laid(720, VERTICAL, *[placed(one) for one in left]),
                                                                        laid(721, VERTICAL, *[placed(one) for one in right]))],
                                     'table': table()}]})
        page.wait_for_selector('oes-field[data-control="713"] wa-input')
        page.wait_for_timeout(100)
        middles = lambda column: page.locator(f'oes-layout[data-control="{column}"] > [data-control]').evaluate_all(
            '(lines) => lines.map((line) => { const box = line.getBoundingClientRect(); return (box.top + box.bottom) / 2; })')
        for beside, field in zip(middles(720), middles(721)):
            self.assertLess(abs(beside - field), 1, (middles(720), middles(721)))


class ACrowdedRow(PageTest):
    """More fields in a row than it has room for: their inputs give way, and what cannot - a tick, its caption - keeps its
    place. Squeezed as an input is, a tick was drawn over the next field's caption."""

    def test_nothing_of_a_field_is_drawn_past_its_end(self):
        flag = placed({'NodeType': 'Field', 'ControlId': 604, 'View': 1, 'TitleLocation': 1,
                       'State': {'Caption': 'Prices include the tax', 'Checked': True}}, WIDTH)
        row = laid(510, HORIZONTAL, *[placed(captioned(600 + n, f'A caption of the field {n}'), WIDTH) for n in range(1, 4)],
                   flag, placed(captioned(605, 'Discount on the document, %'), WIDTH))
        page = self.start({'tabs': [{'title': 'Form', 'controls': [laid(500, HORIZONTAL, row, laid(520, VERTICAL, captioned(521, 'Beside')))],
                                     'table': table()}]})
        page.set_viewport_size({'width': 1650, 'height': 700})   # the inputs have room to give, and must
        page.wait_for_selector('oes-field[data-control="604"] wa-checkbox')
        page.wait_for_timeout(200)
        fields = page.locator('oes-layout[data-control="510"] > oes-field').evaluate_all("""(fields) => fields.map((field) => [
            field.dataset.control, Math.max(...[...field.children].map((part) => part.getBoundingClientRect().right)),
            field.getBoundingClientRect().right])""")
        for control, drawn, end in fields:
            self.assertLessEqual(drawn, end + 1, (control, fields))

    def test_a_column_is_never_narrower_than_what_it_holds(self):
        columns = [laid(520 + n, VERTICAL, *[captioned(530 + 10 * n + line, f'A caption of the column {n}') for line in range(3)]) for n in range(4)]
        page = self.start({'tabs': [{'title': 'Form', 'controls': [laid(510, HORIZONTAL, *columns)], 'table': table()}]})
        page.set_viewport_size({'width': 1500, 'height': 700})   # the four of them want more
        page.wait_for_selector('oes-field[data-control="560"] wa-input')
        page.wait_for_timeout(200)
        boxes = page.locator('oes-layout[data-control="510"] > oes-layout').evaluate_all("""(columns) => columns.map((column) => [
            column.getBoundingClientRect().left, Math.max(...[...column.querySelectorAll('oes-field > *')].map((part) => part.getBoundingClientRect().right))])""")
        for (_, drawn), (left, _) in zip(boxes, boxes[1:]):
            self.assertLessEqual(drawn, left + 1, boxes)


if __name__ == '__main__':
    unittest.main()
