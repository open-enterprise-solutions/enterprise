"""A table's footer, its column groups, what the cursor stands on, the cell's editor, and its columns' views."""
import re
import unittest

from harness import NAME, STOCK, PageTest, column, group, row, tab, table

SIDE_BY_SIDE, ONE_UNDER_ANOTHER, IN_CELL = 0, 1, 2
RIGHT = 0x200
ROW, CHANGE, SELECT, OPEN, TOGGLE, INPUT = 12, 5, 6, 7, 9, 4
# What a column's cells are for (ibProtocol::ibForm::ibProperty::ibFieldView): a box, shown.
FLAG, LABEL = 1, 2

FOOTERS = [column(NAME, 'Name', FooterAlign=0, state={'FooterText': 'Total'}),
           column(STOCK, 'Stock', FooterAlign=RIGHT, state={'FooterText': '150'})]


def footers(page):
    return [text.strip() for text in page.locator('.tabulator-calcs .column-footer').all_inner_texts()]


class Footer(PageTest):
    def test_shows_each_column_s_text(self):
        page = self.start({'tabs': [tab(columns=FOOTERS, footer=True)]})
        self.row('Item 1').wait_for()
        page.wait_for_selector('.column-footer')
        self.assertEqual(footers(page), ['Total', '150'])

    def test_stands_under_the_rows_and_where_its_alignment_puts_it(self):
        page = self.start({'tabs': [tab(columns=FOOTERS, footer=True)]})
        self.row('Item 5').wait_for()
        page.wait_for_selector('.column-footer')
        self.assertEqual(page.locator('.column-footer').nth(1).evaluate('(one) => one.style.justifyContent'), 'flex-end')
        under = page.locator('.tabulator-calcs').first.bounding_box()
        last = self.row('Item 5').bounding_box()
        self.assertGreaterEqual(under['y'], last['y'] + last['height'] - 1)

    def test_is_none_when_the_table_shows_none(self):
        page = self.start({'tabs': [tab(columns=FOOTERS, footer=False)]})
        self.row('Item 1').wait_for()
        self.assertEqual(page.locator('.column-footer').count(), 0)

    def test_a_picture_only_representation_shows_no_text(self):
        columns = [column(NAME, 'Name', state={'FooterText': 'Total', 'Representation': 2})]
        page = self.start({'tabs': [tab(columns=columns, footer=True)]})
        self.row('Item 1').wait_for()
        page.wait_for_selector('.column-footer', state='attached')
        self.assertEqual(footers(page), [''])

    def test_a_group_drawn_as_one_keeps_its_columns_footers(self):
        columns = [group(9, 'Both', FOOTERS, ONE_UNDER_ANOTHER)]
        page = self.start({'tabs': [tab(columns=columns, footer=True)]})
        self.row('Item 1').wait_for()
        page.wait_for_selector('.column-footer')
        self.assertEqual(footers(page), ['Total', '150'])

    def test_a_group_drawn_as_one_says_its_columns_footers_anew(self):
        page = self.start({'tabs': [tab(columns=[group(9, 'Both', FOOTERS, ONE_UNDER_ANOTHER)], footer=True)]})
        self.row('Item 1').wait_for()
        page.wait_for_selector('.column-footer')
        # The module writes the total anew: the group's footer says it, as a column's own does.
        page.evaluate("""() => { window.fake.tab().table.columns[0].NodeChildren[1].State.FooterText = '175';
            window.fake.push(); }""")
        page.wait_for_function("""[...document.querySelectorAll('.tabulator-calcs .column-footer')]
            .some((one) => one.textContent.trim() === '175')""", timeout=5000)
        self.assertEqual(footers(page), ['Total', '175'])


class Groups(PageTest):
    def columns(self, grouping, show_title=False):
        return [group(9, 'Goods', [column(NAME, 'Name'), column(STOCK, 'Stock')], grouping, show_title)]

    def headers(self):
        return [text.strip() for text in self.page.locator('.tabulator-header .tabulator-col-title').all_text_contents()]

    def titles(self):
        """The header cells of a group drawn as one column, in order."""
        return [text.strip() for text in self.page.locator('.tabulator-header .joined.titles > div').all_text_contents()]

    def title(self, text):
        return self.page.locator('.tabulator-header .joined.titles > div', has_text=re.compile(f'^{re.escape(text)}$')).first.bounding_box()

    def cell(self, column_id):
        return self.page.locator(f'.tabulator-tableholder .joined [data-column="{column_id}"]').first.bounding_box()

    def test_side_by_side_is_a_column_each_the_title_over_them(self):
        page = self.start({'tabs': [tab(columns=self.columns(SIDE_BY_SIDE, True))]})
        self.row('Item 1').wait_for()
        self.assertIn('Goods', self.headers())
        self.assertIn('Name', self.headers())
        title = page.locator('.tabulator-col-group', has_text='Goods').bounding_box()
        name = page.locator('.tabulator-col', has_text='Name').last.bounding_box()
        self.assertLessEqual(title['y'], name['y'])
        self.assertGreaterEqual(title['width'], name['width'])
        self.assertEqual(self.rows_text()[0], 'Item 1|10')

    def test_side_by_side_with_no_title_shows_none(self):
        self.start({'tabs': [tab(columns=self.columns(SIDE_BY_SIDE))]})
        self.row('Item 1').wait_for()
        self.assertNotIn('Goods', self.headers())

    def test_one_under_another_stacks_them_in_a_taller_row(self):
        page = self.start({'tabs': [tab(columns=self.columns(ONE_UNDER_ANOTHER))]})
        self.row('Item 1').wait_for()
        lines = page.locator('.tabulator-tableholder .joined.one-under-another').first.locator('[data-column]')
        self.assertEqual(lines.all_text_contents(), ['Item 1', '10'])
        first, second = lines.nth(0).bounding_box(), lines.nth(1).bounding_box()
        self.assertGreater(second['y'], first['y'])
        whole = self.row('Item 1').bounding_box()
        self.assertLessEqual(second['y'] + second['height'], whole['y'] + whole['height'] + 1, 'the row cuts its second line')

    def test_in_cell_lays_them_on_one_line(self):
        page = self.start({'tabs': [tab(columns=self.columns(IN_CELL))]})
        self.row('Item 1').wait_for()
        lines = page.locator('.tabulator-tableholder .joined.in-cell').first.locator('[data-column]')
        self.assertEqual(lines.all_text_contents(), ['Item 1', '10'])
        self.assertEqual(lines.nth(1).bounding_box()['y'], lines.nth(0).bounding_box()['y'])

    def test_in_cell_is_one_header_cell_its_caption(self):
        self.start({'tabs': [tab(columns=self.columns(IN_CELL))]})
        self.row('Item 1').wait_for()
        self.assertEqual(self.headers(), ['Goods'])

    def test_in_cell_showing_its_title_is_still_one_header_cell(self):
        self.start({'tabs': [tab(columns=self.columns(IN_CELL, True))]})
        self.row('Item 1').wait_for()
        self.assertEqual(self.headers(), ['Goods'])

    def nested(self):
        # Quantity over the unit and the ratio: a vertical group holding a column and an in-cell group.
        inner = group(10, 'Unit and ratio', [column(STOCK, 'Unit'), column(4, 'Ratio')], IN_CELL)
        return [group(9, 'Quantity', [column(NAME, 'Quantity'), inner], ONE_UNDER_ANOTHER)]

    def test_a_group_inside_a_group_keeps_its_own_grouping(self):
        page = self.start({'tabs': [tab(columns=self.nested())]})
        self.row('Item 1').wait_for()
        outer = page.locator('.tabulator-tableholder .joined.one-under-another').first
        self.assertEqual(outer.locator('[data-column]').count(), 3)
        # Two lines, not three: the in-cell group is the second one, its two columns side by side in it.
        quantity, unit, ratio = self.cell(NAME), self.cell(STOCK), self.cell(4)
        self.assertEqual(unit['y'], ratio['y'])
        self.assertGreater(ratio['x'], unit['x'])
        self.assertGreater(unit['y'], quantity['y'])
        # …and the column over them as wide as the two.
        self.assertEqual(quantity['x'], unit['x'])
        self.assertAlmostEqual(quantity['x'] + quantity['width'], ratio['x'] + ratio['width'], delta=1)

    def test_an_in_cell_group_inside_a_group_titles_its_line_with_its_caption(self):
        self.start({'tabs': [tab(columns=self.nested())]})
        self.row('Item 1').wait_for()
        # One cell over the in-cell group's columns, its caption: not one a column.
        self.assertEqual(self.titles(), ['Quantity', 'Unit and ratio'])
        merged, unit, ratio = self.title('Unit and ratio'), self.cell(STOCK), self.cell(4)
        self.assertEqual(merged['x'], unit['x'])
        self.assertAlmostEqual(merged['x'] + merged['width'], ratio['x'] + ratio['width'], delta=1)

    def test_a_group_inside_a_group_keeps_its_footers_laid_as_it(self):
        inner = group(10, 'Unit and ratio', [column(STOCK, 'Unit', state={'FooterText': 'pcs'}),
                                             column(4, 'Ratio', state={'FooterText': '1'})], IN_CELL)
        columns = [group(9, 'Quantity', [column(NAME, 'Quantity', state={'FooterText': '150'}), inner], ONE_UNDER_ANOTHER)]
        page = self.start({'tabs': [tab(columns=columns, footer=True)]})
        self.row('Item 1').wait_for()
        page.wait_for_selector('.column-footer')
        self.assertEqual(footers(page), ['150', 'pcs', '1'])
        placed = page.locator('.tabulator-calcs .joined.one-under-another > div')
        quantity, unit, ratio = (placed.nth(n).bounding_box() for n in range(3))
        self.assertEqual(unit['y'], ratio['y'])
        self.assertGreater(unit['y'], quantity['y'])
        # Each under its column.
        self.assertAlmostEqual(ratio['x'], self.cell(4)['x'], delta=1)

    def test_a_titled_side_by_side_group_inside_a_group_is_drawn_not_dropped(self):
        inner = group(10, 'Unit and ratio', [column(STOCK, 'Unit'), column(4, 'Ratio')], SIDE_BY_SIDE, True)
        columns = [group(9, 'Quantity', [column(NAME, 'Quantity'), inner], ONE_UNDER_ANOTHER)]
        page = self.start({'tabs': [tab(columns=columns)]})
        self.row('Item 1').wait_for()
        outer = page.locator('.tabulator-tableholder .joined.one-under-another').first
        self.assertEqual(outer.locator('[data-column]').count(), 3)
        self.assertEqual(self.cell(STOCK)['y'], self.cell(4)['y'])
        # Its title shown: a line of the header over its columns' titles, as the desktop gives it a band.
        self.assertEqual(self.titles(), ['Quantity', 'Unit and ratio', 'Unit', 'Ratio'])
        caption, unit, ratio = self.title('Unit and ratio'), self.title('Unit'), self.title('Ratio')
        self.assertGreater(unit['y'], caption['y'])
        self.assertEqual(caption['x'], unit['x'])
        self.assertAlmostEqual(caption['x'] + caption['width'], ratio['x'] + ratio['width'], delta=1)

    def lines(self, second, widths=(80, 120, 60, 140, 70, 90), selection=1):
        """A stack of two lines side by side: three columns over the ones given (ids 21-26), each asking its width."""
        captions = ['Customer', 'Phones', 'Car', 'Payer', 'Plate', 'VIN']
        made = [column(21 + n, captions[n], Width=widths[n]) for n in range(6)]
        rows = [{'id': n, 'parent': 0, 'container': False, 'readOnly': False, 'group': '',
                 'cells': {str(21 + k): f'{captions[k]} {n}' for k in range(6)}} for n in range(1, 4)]
        lines = [group(10, 'First', made[:3], SIDE_BY_SIDE), group(11, 'Second', made[3:3 + second], SIDE_BY_SIDE)]
        return {'tabs': [tab(columns=[group(9, 'Both', lines, ONE_UNDER_ANOTHER)], rows=rows, footer=True,
                             selection=selection)]}

    def test_lines_of_as_many_columns_stand_in_one_grid(self):
        self.start(self.lines(3))
        self.row('Customer 1').wait_for()
        # The k-th column of each line under the k-th of the other, as wide as the wider of the two asks.
        for upper, lower in ((21, 24), (22, 25), (23, 26)):
            top, bottom = self.cell(upper), self.cell(lower)
            self.assertGreater(bottom['y'], top['y'])
            self.assertAlmostEqual(top['x'], bottom['x'], delta=1)
            self.assertAlmostEqual(top['width'], bottom['width'], delta=1)
        # The tracks share the width as the columns ask: 120 : 90 for the second and the third (the first has the row's own).
        second, third = self.cell(22)['width'], self.cell(23)['width']
        self.assertAlmostEqual(second / third, 120 / 90, delta=0.05)

    def test_each_column_of_a_line_has_its_header_cell_over_it(self):
        self.start(self.lines(3))
        self.row('Customer 1').wait_for()
        self.assertEqual(self.titles(), ['Customer', 'Phones', 'Car', 'Payer', 'Plate', 'VIN'])
        for caption, column_id in (('Customer', 21), ('Plate', 25), ('VIN', 26)):
            over, under = self.title(caption), self.cell(column_id)
            self.assertAlmostEqual(over['x'], under['x'], delta=1)
            self.assertAlmostEqual(over['width'], under['width'], delta=1)
        self.assertGreater(self.title('Payer')['y'], self.title('Customer')['y'])

    def test_a_shorter_line_s_last_column_takes_the_tracks_left(self):
        self.start(self.lines(2))
        self.row('Customer 1').wait_for()
        payer, plate, car = self.cell(24), self.cell(25), self.cell(23)
        self.assertAlmostEqual(payer['x'], self.cell(21)['x'], delta=1)
        self.assertAlmostEqual(plate['x'], self.cell(22)['x'], delta=1)
        self.assertAlmostEqual(plate['x'] + plate['width'], car['x'] + car['width'], delta=1)
        plate_title, car_title = self.title('Plate'), self.title('Car')
        self.assertAlmostEqual(plate_title['x'] + plate_title['width'], car_title['x'] + car_title['width'], delta=1)

    def test_a_stack_inside_a_stack_lines_up_its_columns_among_themselves(self):
        captions = ['Customer', 'Car', 'Payer', 'Plate', 'Driver', 'VIN']
        made = [column(21 + n, captions[n], Width=width) for n, width in enumerate((200, 60, 60, 200, 60, 200))]
        rows = [{'id': 1, 'parent': 0, 'container': False, 'readOnly': False, 'group': '',
                 'cells': {str(21 + k): f'{captions[k]} 1' for k in range(6)}}]
        inner = group(12, 'Second', [group(10, 'Payer', made[2:4], SIDE_BY_SIDE),
                                     group(11, 'Driver', made[4:], SIDE_BY_SIDE)], ONE_UNDER_ANOTHER)
        outer = group(9, 'All', [group(13, 'First', made[:2], SIDE_BY_SIDE), inner], ONE_UNDER_ANOTHER)
        self.start({'tabs': [tab(columns=[outer], rows=rows)]})
        self.row('Customer 1').wait_for()
        # Its lines' columns stand under each other…
        for upper, lower in ((23, 25), (24, 26)):
            self.assertAlmostEqual(self.cell(upper)['x'], self.cell(lower)['x'], delta=1)
            self.assertAlmostEqual(self.cell(upper)['width'], self.cell(lower)['width'], delta=1)
        # …not under the outer line's: a width is tied to its own stack's slot (ForEachWidthPeer), the 60 under a 200
        # stays narrow.
        self.assertLess(self.cell(23)['width'], self.cell(21)['width'] / 2)
        # It runs across the outer line, its header over its cells.
        self.assertAlmostEqual(self.cell(24)['x'] + self.cell(24)['width'], self.cell(22)['x'] + self.cell(22)['width'],
                               delta=1)
        self.assertAlmostEqual(self.title('Plate')['x'], self.cell(24)['x'], delta=1)

    def test_the_footers_of_a_grid_stand_under_their_columns(self):
        page = self.start(self.lines(3))
        self.row('Customer 1').wait_for()
        page.wait_for_selector('.tabulator-calcs .joined')
        cells = page.locator('.tabulator-calcs .joined > div')
        self.assertEqual(cells.count(), 6)
        for n, column_id in enumerate(range(21, 27)):
            self.assertAlmostEqual(cells.nth(n).bounding_box()['x'], self.cell(column_id)['x'], delta=1)

    def test_a_column_of_a_line_is_marked_and_edited_by_itself(self):
        page = self.start(self.lines(2, selection=0))
        page.locator('.tabulator-row', has_text='Customer 2').locator('[data-column="25"]').click()
        page.wait_for_function("document.querySelector('.current-cell')?.dataset.column === '25'")
        self.assertEqual(page.locator('.current-cell').text_content().strip(), 'Plate 2')
        # Its own editor, its own value and what was typed into it — not its neighbours' in the line.
        page.locator('.tabulator-row', has_text='Customer 2').locator('[data-column="25"]').dblclick()
        page.wait_for_selector('.tabulator-cell wa-input.cell-editor')
        self.assertEqual(page.locator('.tabulator-cell wa-input').evaluate('(field) => field.value'), 'Plate 2')
        page.keyboard.press('End')
        page.keyboard.type('X')
        page.keyboard.press('Enter')
        page.wait_for_function("window.fake.events(5).length > 0")
        self.assertEqual(self.sent(CHANGE)[0]['Args'], {'Row': 2, 'Column': 25, 'Text': 'Plate 2X'})

    def test_a_hidden_column_of_a_group_is_not_drawn(self):
        hidden = column(STOCK, 'Stock', state={'Visible': False})
        columns = [group(9, 'Goods', [column(NAME, 'Name'), hidden, column(4, 'Extra')], ONE_UNDER_ANOTHER)]
        page = self.start({'tabs': [tab(columns=columns)]})
        self.row('Item 1').wait_for()
        self.assertEqual(page.locator('.tabulator-tableholder .joined').first.locator(f'[data-column="{STOCK}"]').count(), 0)

    def test_a_hidden_group_is_not_drawn(self):
        columns = [column(NAME, 'Name'), {**group(9, 'Goods', [column(STOCK, 'Stock')], SIDE_BY_SIDE),
                                          'State': {'Caption': 'Goods', 'Visible': False}}]
        self.start({'tabs': [tab(columns=columns)]})
        self.row('Item 1').wait_for()
        self.assertNotIn('Stock', self.headers())


class DrawnOnce(PageTest):
    """The rows of a list are put into the page once as it opens, and stay in it while another tab is up: drawn anew, they took
    most of what an opening took (2026-12-28)."""
    TAKEN = """window.taken = 0; new MutationObserver((changes) => changes.forEach((change) => change.removedNodes.forEach((node) => {
        if (node instanceof Element && node.classList.contains('tabulator-row')) window.taken++; }))).observe(document, { childList: true, subtree: true });"""

    def show(self, *tabs):
        return self.start({'tabs': list(tabs)}, before=lambda page: page.add_init_script(self.TAKEN))

    def test_an_opening_list_draws_its_rows_once(self):
        page = self.show(tab(rows=[row(n, f'Item {n}') for n in range(1, 101)]))
        self.row('Item 1').wait_for()
        page.wait_for_timeout(300)
        self.assertEqual(page.evaluate('window.taken'), 0)

    def test_a_tab_gone_back_to_keeps_its_rows(self):
        page = self.show(tab('First'), tab('Second'))
        self.row('Item 1').wait_for()
        page.evaluate('window.taken = 0')
        page.locator('.tabs .tab', has_text='Second').click()
        page.wait_for_function("document.querySelector('.tabs .tab[aria-selected=\"true\"]')?.title === 'Second'")
        page.wait_for_timeout(300)
        page.locator('.tabs .tab', has_text='First').click()
        page.wait_for_function("document.querySelector('.tabs .tab[aria-selected=\"true\"]')?.title === 'First'")
        page.wait_for_timeout(300)
        self.assertEqual(page.evaluate('window.taken'), 0)

    def back_and_forth(self, away=''):
        """Another tab picked and the first gone back to, something done while it was away."""
        page = self.page
        page.locator('.tabs .tab', has_text='Second').click()
        page.wait_for_function("document.querySelector('.tabs .tab[aria-selected=\"true\"]')?.title === 'Second'")
        page.wait_for_timeout(200)
        page.evaluate(f'() => {{ {away} }}')
        page.locator('.tabs .tab', has_text='First').click()
        page.wait_for_function("document.querySelector('.tabs .tab[aria-selected=\"true\"]')?.title === 'First'")

    def test_a_list_read_whole_and_higher_than_its_window_is_there_when_gone_back_to(self):
        page = self.show(tab('First', rows=[row(n, f'Item {n}') for n in range(1, 16)]), tab('Second'))
        page.set_viewport_size({'width': 1000, 'height': 420})
        self.row('Item 1').wait_for()
        page.wait_for_function("document.querySelector('.grid-frame.paged') !== null")
        self.back_and_forth()
        self.row('Item 1').wait_for()

    def test_a_list_changed_while_another_tab_was_up_shows_its_rows(self):
        self.show(tab('First'), tab('Second'))
        self.row('Item 1').wait_for()
        self.back_and_forth("""const { table } = window.fake.tabs[0]; table.version = 2;
            table.rows = Array.from({ length: 60 }, (one, at) => ({ ...table.rows[0], id: at + 1, cells: { ...table.rows[0].cells, 2: `New ${at + 1}` } }));""")
        self.row('New 1').first.wait_for()

    def test_a_window_lower_and_high_again_keeps_them_and_a_narrower_one_fits_its_columns(self):
        page = self.show(tab(rows=[row(n, f'Item {n}') for n in range(1, 101)]))
        self.row('Item 1').wait_for()
        page.locator('.output .tab').click()
        page.wait_for_timeout(200)
        page.locator('.output .tab').click()
        page.wait_for_timeout(200)
        self.assertEqual(page.evaluate('window.taken'), 0)
        width = lambda: page.locator('.tabulator-header .tabulator-col').first.bounding_box()['width']
        before = width()
        page.set_viewport_size({'width': 900, 'height': 800})
        page.wait_for_timeout(300)
        self.assertLess(width(), before)


class ChangedInPlace(PageTest):
    """A value that changes and moves no row comes as its row alone (State's Changed): that row is drawn, and nothing is read or
    drawn beside it - a cell typed into an invoice of a hundred lines had all of them read and drawn again (2026-12-28)."""
    ROWS = [row(n, f'Item {n}', str(n * 10), read_only=False) for n in range(1, 61)]

    def setUp(self):
        super().setUp()
        self.page = self.start({'tabs': [tab(rows=self.ROWS)]})
        self.row('Item 1').wait_for()
        self.page.wait_for_timeout(200)
        self.page.evaluate("""() => { window.asked = window.fake.reads().length;
            for (const one of document.querySelectorAll('.tabulator-tableholder .tabulator-row')) one.wasHere = true; }""")

    def change(self, *rows):
        self.page.evaluate("""(rows) => { const { table } = window.fake.tabs[0]; table.changed = rows;
            for (const row of rows) table.rows[table.rows.findIndex((one) => one.id === row.id)] = row; window.fake.push(); }""", list(rows))

    def test_it_is_drawn_and_no_other_is_read_or_drawn(self):
        page = self.page
        page.evaluate("document.querySelector('.tabulator-tableholder').scrollTop = 40")
        self.change(row(3, 'Item 3', '999', read_only=False))
        page.wait_for_function("document.querySelector('.tabulator-tableholder').textContent.includes('999')")
        self.assertEqual(page.evaluate('window.fake.reads().length - window.asked'), 0)
        self.assertTrue(page.evaluate("[...document.querySelectorAll('.tabulator-tableholder .tabulator-row')].every((one) => one.wasHere)"))
        self.assertEqual(page.evaluate("document.querySelector('.tabulator-tableholder').scrollTop"), 40)

    def test_the_cell_being_typed_in_is_left_to_its_editor(self):
        page = self.page
        self.row('Item 1').locator('.tabulator-cell').first.dblclick()
        page.wait_for_function("document.activeElement?.classList.contains('cell-editor')")
        page.keyboard.type('Bolt')
        self.change(row(1, 'Item one', '11', read_only=False))
        page.wait_for_function("document.querySelector('.tabulator-tableholder .tabulator-row').textContent.includes('11')")
        self.assertEqual(page.evaluate("document.activeElement.value"), 'Bolt')
        page.keyboard.press('Escape')
        page.wait_for_function("document.querySelector('.tabulator-tableholder .tabulator-row').textContent.includes('Item one')")

    def test_changed_back_it_is_drawn_back(self):
        """What a row read before is compared with is forgotten with the rows: read anew and changed to the very same, it is drawn."""
        page = self.page
        text = "document.querySelector('.tabulator-tableholder .tabulator-row').textContent"
        for stock in ('77', '88', '77'):
            self.change(row(1, 'Item 1', stock, read_only=False))
            page.wait_for_function(f"{text}.includes('{stock}')", timeout=3000)
        page.evaluate("() => { const { table } = window.fake.tabs[0]; delete table.changed; table.version = 2; table.rows[0].cells[3] = '5'; window.fake.push(); }")
        page.wait_for_function(f"!{text}.includes('77')", timeout=3000)
        self.change(row(1, 'Item 1', '77', read_only=False))
        page.wait_for_function(f"{text}.includes('77')", timeout=3000)


class Widths(PageTest):
    """The columns share the table's width, and a border dragged moves them, as the desktop's do (docs/private/column-groups.md):
    in proportion to what they ask for, whatever room there is over; a border goes with the pointer, what is before it stands
    still, what is after it gives or takes in proportion (Max, 2026-12-28)."""
    RESIZE = 15

    def show(self, *widths):
        columns = [{**column(n, f'C{n}'), 'Width': width} for n, width in enumerate(widths, NAME)]
        page = self.start({'tabs': [tab(columns=columns)]})
        page.wait_for_function("document.querySelectorAll('.tabulator-row .tabulator-cell').length > 0")
        page.wait_for_timeout(200)
        return page

    def widths(self):
        return self.page.evaluate("""[...document.querySelectorAll('.tabulator-header .tabulator-col')].map((one) => Math.round(one.getBoundingClientRect().width))""")

    def room(self):
        return self.page.evaluate("document.querySelector('.tabulator-tableholder').clientWidth")

    def drag(self, at, by, drop=True):
        """The border after a column taken and dragged, several moves on the way."""
        box = self.page.locator('.tabulator-header .tabulator-col').nth(at).bounding_box()
        edge, middle = box['x'] + box['width'], box['y'] + box['height'] / 2
        self.page.mouse.move(edge - 1, middle)
        self.page.mouse.down()
        self.page.mouse.move(edge - 1 + by, middle, steps=6)
        if drop:
            self.page.mouse.up()
        self.page.wait_for_timeout(200)

    def told(self):
        """The widths the server was told: they wait for the next call, here the frame it is asked to be read for."""
        self.page.evaluate('window.fake.push()')
        held = f"window.fake.calls.flatMap((call) => call.params?.Pending ?? []).filter((one) => one.Event === {self.RESIZE})"
        self.page.wait_for_function(f'{held}.length > 0')
        return self.page.evaluate(held)

    def test_the_room_over_is_shared_in_proportion(self):
        self.show(200, 100, 300)
        widths, room = self.widths(), self.room()
        self.assertEqual(sum(widths), room)
        # The first one's expander is over what it asks for, and is not stretched.
        self.assertAlmostEqual(widths[2] / widths[1], 3, delta=0.05)
        self.assertGreater(widths[0], 2 * widths[1])
        self.assertLess(widths[0], 2 * widths[1] + 40)

    def test_a_table_too_narrow_scrolls_and_squeezes_none(self):
        self.show(700, 800, 900)
        widths = self.widths()
        self.assertEqual(widths[1:], [800, 900])
        self.assertGreater(self.page.evaluate("document.querySelector('.tabulator-tableholder').scrollWidth"), self.room())

    def test_a_border_goes_with_the_pointer_and_those_after_it_give(self):
        self.show(200, 200, 200, 400)
        before, room = self.widths(), self.room()
        self.drag(1, 90)
        after = self.widths()
        self.assertEqual(after[0], before[0])
        self.assertEqual(after[1], before[1] + 90)
        self.assertEqual(sum(after), room)
        self.assertAlmostEqual(after[3] / after[2], 2, delta=0.05)

    def test_a_column_is_dragged_narrower_than_it_asked(self):
        self.show(200, 200, 200)
        before = self.widths()
        self.drag(1, -before[1])
        after = self.widths()
        self.assertEqual(after[0], before[0])
        self.assertEqual(after[1], 24)
        self.assertEqual(sum(after), self.room())

    def test_dragged_back_they_are_what_they_were(self):
        self.show(200, 200, 200, 400)
        before = self.widths()
        self.drag(0, 300, drop=False)
        self.assertNotEqual(self.widths(), before)
        box = self.page.locator('.tabulator-header .tabulator-col').nth(0).bounding_box()
        self.page.mouse.move(box['x'] + before[0] - 1, box['y'] + 5, steps=5)
        self.page.mouse.up()
        self.assertEqual(self.widths(), before)

    def test_let_go_of_they_stay_and_the_server_is_told_the_one(self):
        page = self.show(200, 200, 200, 400)
        first = self.widths()[1]
        self.drag(1, 90)
        after = self.widths()
        # The server's answer says its new width: nothing moves for it.
        page.evaluate(f"""() => {{ const {{ table }} = window.fake.tabs[0]; table.columns[1].Width = {first + 90}; table.version = 2; }}""")
        self.assertEqual([(one['Args']['Column'], one['Args']['Width']) for one in self.told()], [(NAME + 1, first + 90)])
        page.wait_for_timeout(400)
        self.assertEqual(self.widths(), after)

    def test_the_border_of_a_stack_is_each_of_its_columns(self):
        self.page = self.start({'tabs': [tab(columns=[group(9, 'Goods', [column(NAME, 'Name'), column(STOCK, 'Stock')], ONE_UNDER_ANOTHER),
                                                      column(20, 'Other')])]})
        self.row('Item 1').wait_for()
        before = self.widths()
        self.drag(0, 60)
        self.assertEqual(self.widths()[0], before[0] + 60)
        told = self.told()
        self.assertEqual([one['Args']['Column'] for one in told], [NAME, STOCK])
        self.assertEqual(len({one['Args']['Width'] for one in told}), 1)


class ReadingOn(PageTest):
    """A page comes later than the person got to the end of the rows held: the rows on view stay where they stand, whatever
    comes after them or before them and however many of the others are let go of (Max, 2026-12-28: the table was empty)."""
    # The rows on view: how much of the window they cover, and the first of them - its name and where it stands.
    SEEN = """(() => { const holder = document.querySelector('.tabulator-tableholder'), box = holder.getBoundingClientRect();
        const rows = [...holder.querySelectorAll('.tabulator-row')].map((one) => ({ box: one.getBoundingClientRect(), name: one.querySelector('.tabulator-cell').innerText.trim() }))
            .filter((one) => one.box.bottom > box.top + 1 && one.box.top < box.bottom - 1);
        const covered = rows.reduce((sum, one) => sum + Math.min(one.box.bottom, box.bottom) - Math.max(one.box.top, box.top), 0);
        return { covered: Math.round(100 * covered / holder.clientHeight), first: rows[0]?.name, stands: Math.round((rows[0]?.box.top ?? 0) - box.top) }; })()"""

    def setUp(self):
        super().setUp()
        self.page = self.start({'tabs': [tab(rows=[row(n, f'Item {n}') for n in range(1, 401)])], 'fetchLatency': 250})
        self.row('Item 1').wait_for()

    def goes(self, top):
        """The window put there at once, what it shows then, and what it shows once the page came."""
        self.page.evaluate(f"""() => {{ const holder = document.querySelector('.tabulator-tableholder'); window.asked = window.fake.reads().length;
            holder.scrollTop = {top}; }}""")
        self.page.wait_for_timeout(120)
        before = self.page.evaluate(self.SEEN)
        self.page.wait_for_function('window.fake.reads().length > window.asked')
        self.page.wait_for_timeout(700)
        return before, self.page.evaluate(self.SEEN)

    def test_a_late_page_leaves_the_rows_on_view_where_they_stand(self):
        for way in ['holder.scrollHeight'] * 4 + ['0'] * 3:
            before, after = self.goes(way)
            self.assertEqual(before['covered'], 100, way)
            self.assertEqual(after['covered'], 100, way)
            self.assertEqual(after['first'], before['first'], way)
            self.assertAlmostEqual(after['stands'], before['stands'], delta=1, msg=way)


class RowSelection(PageTest):
    def test_the_row_is_marked_and_no_cell(self):
        page = self.start({'tabs': [tab(selection=1)]})
        self.row('Item 2').click()
        page.wait_for_function("document.querySelector('.current-row')?.textContent.includes('Item 2')")
        self.assertEqual(page.locator('.current-cell').count(), 0)

    def test_a_second_click_on_the_row_leaves_it_marked(self):
        page = self.start({'tabs': [tab(selection=1)]})
        self.row('Item 2').click()
        self.row('Item 2').click()
        page.wait_for_timeout(100)
        self.assertEqual(page.locator('.current-row').count(), 1)

    def test_the_keys_work_after_a_click_with_nothing_else_focused(self):
        page = self.start({'tabs': [tab(selection=1)]})
        self.row('Item 2').click()
        page.keyboard.press('ArrowDown')
        page.wait_for_function("document.querySelector('.current-row')?.textContent.includes('Item 3')")

    def test_the_table_takes_the_focus_as_its_form_opens(self):
        page = self.start({'tabs': [tab(selection=1, currentRow=2)]})
        self.row('Item 2').wait_for()
        page.wait_for_function("document.querySelector('oes-table .grid') === document.activeElement")
        page.keyboard.press('ArrowDown')
        page.wait_for_function("document.querySelector('.current-row')?.textContent.includes('Item 3')")

    def test_the_table_takes_the_focus_from_the_button_that_opened_its_form(self):
        page = self.start({'tabs': [tab(selection=1)]})
        self.row('Item 2').wait_for()
        page.evaluate("""() => { const button = document.createElement('button'); document.querySelector('.client-window header').append(button);
            button.focus(); window.fake.open(window.fakeSecond); }""".replace('window.fakeSecond', "{title: 'Second', table: window.fake.tab().table}"))
        page.wait_for_function("document.activeElement === document.querySelector('oes-clientform:not([hidden]) oes-table .grid')")

    def test_the_cursor_is_lighter_while_the_keys_go_elsewhere(self):
        page = self.start({'tabs': [{**tab(selection=1, currentRow=2), 'fields': [{'id': 50, 'caption': 'Name'}]}]})
        self.row('Item 2').click()
        colour = "getComputedStyle(document.querySelector('.current-row')).backgroundColor"
        taken = page.evaluate(colour)
        page.locator('oes-field wa-input').click()
        self.assertNotEqual(page.evaluate(colour), taken)

    def test_the_ends_and_a_page(self):
        page = self.start({'tabs': [tab(selection=1, currentRow=2)]})
        self.row('Item 2').wait_for()
        page.locator('oes-table .grid').focus()
        for key, name in (('End', 'Item 5'), ('Home', 'Item 1'), ('PageDown', 'Item 5'), ('PageUp', 'Item 1')):
            page.keyboard.press(key)
            page.wait_for_function("(name) => document.querySelector('.current-row')?.textContent.includes(name)", arg=name)

    def test_the_arrows_sideways_mark_a_cell_and_back_past_it_the_row_is_whole(self):
        page = self.start({'tabs': [tab(selection=1)]})
        self.row('Item 2').click()
        page.keyboard.press('ArrowRight')
        page.wait_for_function("document.querySelector('.current-cell')?.textContent.trim() === 'Item 2'")
        page.keyboard.press('ArrowRight')
        page.wait_for_function("document.querySelector('.current-cell')?.textContent.trim() === '20'")
        page.keyboard.press('ArrowLeft')
        page.keyboard.press('ArrowLeft')
        page.wait_for_function("document.querySelector('.current-cell') === null")

    def test_the_keys_outlive_the_row_clicked_being_drawn_anew(self):
        page = self.start({'tabs': [tab(selection=1)]})
        self.row('Item 2').click()
        page.evaluate("""() => { const box = document.querySelector('oes-table');
            box.table.getRows().forEach((one) => one.reformat()); }""")
        page.keyboard.press('ArrowDown')
        page.wait_for_function("document.querySelector('.current-row')?.textContent.includes('Item 3')")

    def test_a_cell_is_no_stop_of_tab(self):
        page = self.start({'tabs': [tab(selection=1)]})
        self.row('Item 2').wait_for()
        self.assertEqual(page.locator('.tabulator-cell[tabindex]').count(), 0)

    def test_tab_goes_on_to_the_next_row(self):
        page = self.start({'tabs': [tab(selection=0)]})
        self.row('Item 2').locator('.tabulator-cell', has_text='20').click()
        page.keyboard.press('Tab')
        page.wait_for_function("document.querySelector('.current-cell')?.textContent.trim() === 'Item 3'")

    def test_a_column_dragged_says_where_it_stands(self):
        page = self.start({'tabs': [tab()]})
        self.row('Item 1').wait_for()
        name = page.locator('.tabulator-col', has_text='Name').bounding_box()
        stock = page.locator('.tabulator-col', has_text='Stock').bounding_box()
        page.mouse.move(name['x'] + 20, name['y'] + name['height'] / 2)
        page.mouse.down()
        page.wait_for_timeout(300)
        page.mouse.move(stock['x'] + 200, stock['y'] + stock['height'] / 2, steps=8)
        page.mouse.move(stock['x'] + stock['width'] - 4, stock['y'] + stock['height'] / 2, steps=8)
        page.mouse.up()
        page.wait_for_function("window.fake.calls.flatMap((call) => [call.params, ...(call.params?.Pending ?? [])]).some((one) => one?.Event === 11)"
                               " || document.querySelector('.tabulator-col').textContent.includes('Stock')")
        page.locator('.command-bar wa-button', has_text='View mode').click()
        page.wait_for_function("window.fake.calls.flatMap((call) => [call.params, ...(call.params?.Pending ?? [])]).some((one) => one?.Event === 11)")
        moved = page.evaluate("window.fake.calls.flatMap((call) => [call.params, ...(call.params?.Pending ?? [])]).find((one) => one?.Event === 11)")
        self.assertEqual(moved['Args'], {'Column': NAME, 'Holder': 0, 'Position': 1})

    def test_a_group_s_columns_are_not_dragged(self):
        columns = [group(9, 'Goods', [column(NAME, 'Name'), column(STOCK, 'Stock')], SIDE_BY_SIDE)]
        page = self.start({'tabs': [tab(columns=columns)]})
        self.row('Item 1').wait_for()
        self.assertEqual(page.locator('.tabulator-moving').count(), 0)
        self.assertFalse(page.evaluate("document.querySelector('.tabulator-col').hasAttribute('draggable')"))


class SeveralRows(PageTest):
    """Several rows picked out (SelectionMode, MultiRow): with Ctrl one by one, with Shift from where the picking began."""

    def several(self, mode=1):
        page = self.start({'tabs': [tab(node={'SelectionMode': mode})]})
        self.row('Item 5').wait_for()
        return page

    def marked(self):
        return [text.strip() for text in self.page.locator('.tabulator-row.selected-row .tabulator-cell:first-child').all_text_contents()]

    def told(self):
        """What the last Row said: held until the page's next call, and gone with it."""
        self.page.locator('.command-bar wa-button', has_text='View mode').click()
        self.page.wait_for_function("window.fake.calls.some((call) => (call.params?.Pending ?? []).some((held) => held.Event === 12))")
        return self.page.evaluate("window.fake.calls.flatMap((call) => call.params?.Pending ?? []).filter((one) => one.Event === 12).at(-1)")['Args']

    def test_ctrl_adds_a_row_and_shift_takes_the_rows_between(self):
        self.several()
        self.row('Item 1').click()
        self.row('Item 3').click(modifiers=['Control'])
        self.assertEqual(self.marked(), ['Item 1', 'Item 3'])
        self.row('Item 5').click(modifiers=['Shift'])
        self.assertEqual(self.marked(), ['Item 3', 'Item 4', 'Item 5'])
        self.assertEqual(self.told()['Rows'], [3, 4, 5])

    def test_ctrl_lets_a_row_go_and_a_plain_click_all_of_them(self):
        self.several()
        self.row('Item 1').click()
        self.row('Item 2').click(modifiers=['Control'])
        self.row('Item 3').click(modifiers=['Control'])
        self.row('Item 2').click(modifiers=['Control'])
        self.assertEqual(self.marked(), ['Item 1', 'Item 3'])
        self.row('Item 4').click()
        self.assertEqual(self.marked(), [])
        self.assertNotIn('Rows', self.told())

    def test_the_arrows_with_shift_pick_the_rows_on_the_way(self):
        page = self.several()
        self.row('Item 2').click()
        page.keyboard.press('Shift+ArrowDown')
        page.keyboard.press('Shift+ArrowDown')
        self.assertEqual(self.marked(), ['Item 2', 'Item 3', 'Item 4'])
        page.keyboard.press('Shift+ArrowUp')
        self.assertEqual(self.marked(), ['Item 2', 'Item 3'])
        page.keyboard.press('ArrowDown')
        self.assertEqual(self.marked(), [])

    def test_shift_picks_from_the_row_the_server_put_the_cursor_on(self):
        # No row was gone to by the person: the first one stays picked out at the second step (2026-12-27).
        page = self.several()
        page.locator('oes-table .grid').evaluate("(grid) => { const table = grid.closest('oes-table'); table.select(2); (grid.querySelector('[tabindex]') ?? grid).focus(); }")
        for _ in range(3):
            page.keyboard.press('Shift+ArrowDown')
        self.assertEqual(self.marked(), ['Item 2', 'Item 3', 'Item 4', 'Item 5'])

    def test_the_menu_on_one_of_them_is_about_them_all(self):
        self.several()
        self.row('Item 1').click()
        self.row('Item 3').click(modifiers=['Shift'])
        self.row('Item 2').click(button='right')
        self.assertEqual(self.marked(), ['Item 1', 'Item 2', 'Item 3'])
        self.row('Item 5').click(button='right')
        self.assertEqual(self.marked(), [])

    def test_a_table_of_one_row_picks_none_beside_it(self):
        self.several(mode=0)
        self.row('Item 1').click()
        self.row('Item 3').click(modifiers=['Control'])
        self.row('Item 5').click(modifiers=['Shift'])
        self.assertEqual(self.marked(), [])
        self.assertNotIn('Rows', self.told())


class ContextMenu(PageTest):
    MENU = [{'Id': 11, 'Caption': 'Add'}, {'Id': 12, 'Caption': 'Delete', 'Enabled': False}]

    def open(self, **extra):
        page = self.start({'tabs': [tab(contextMenu=self.MENU, **extra)]})
        self.row('Item 1').wait_for()
        return page

    def test_on_a_row_it_moves_the_cursor_and_offers_the_commands(self):
        page = self.open()
        self.row('Item 2').click(button='right')
        page.wait_for_selector('.popup-menu:popover-open')
        self.assertEqual(page.locator('.popup-menu button').all_inner_texts(), ['Add', 'Delete'])
        page.wait_for_function("document.querySelector('.current-row')?.textContent.includes('Item 2')")

    def test_past_the_last_row_it_offers_them_too(self):
        page = self.open()
        last = self.row('Item 5').bounding_box()
        page.mouse.click(last['x'] + 100, last['y'] + last['height'] + 60, button='right')
        page.wait_for_selector('.popup-menu:popover-open')
        self.assertEqual(page.locator('.popup-menu button').count(), 2)

    def test_in_an_empty_table_too(self):
        page = self.start({'tabs': [tab(contextMenu=self.MENU, rows=[])]})
        frame = page.locator('oes-table .grid-frame').bounding_box()
        page.mouse.click(frame['x'] + 100, frame['y'] + frame['height'] - 20, button='right')
        page.wait_for_selector('.popup-menu:popover-open')

    def test_a_text_too_long_loses_its_middle(self):
        text = 'Limited liability company of fasteners and bolts'
        page = self.start({'tabs': [tab(rows=[row(1, text)], columns=[column(NAME, 'A caption that does not fit into the width'), column(STOCK, 'Stock', Width=1100)])]})
        cell = page.locator('.tabulator-row .cut').first
        cell.wait_for()
        self.assertEqual(cell.evaluate('(one) => one.textContent'), text, 'the whole text stands behind the cut')
        self.assertEqual(cell.get_attribute('title'), text)
        widths = cell.evaluate("""(one) => {
            const start = one.querySelector('.cut-start'), end = one.querySelector('.cut-end');
            return { cell: one.closest('.tabulator-cell').clientWidth, whole: one.getBoundingClientRect().width,
                     start: start.clientWidth, end: end.clientWidth,
                     startCut: start.scrollWidth > start.clientWidth, endCut: end.firstChild.getBoundingClientRect().width > end.clientWidth,
                     endAtItsEnd: end.firstChild.getBoundingClientRect().right === end.getBoundingClientRect().right };
        }""")
        self.assertLessEqual(widths['whole'], widths['cell'])
        self.assertTrue(widths['startCut'] and widths['endCut'], widths)
        self.assertTrue(widths['endAtItsEnd'], widths)
        self.assertAlmostEqual(widths['start'], widths['end'], delta=widths['cell'] * 0.15)
        caption = page.locator('.tabulator-col .cut').first
        self.assertLessEqual(caption.bounding_box()['width'], page.locator('.tabulator-col').first.bounding_box()['width'])

    def test_a_text_that_fits_reads_as_one(self):
        page = self.start({'tabs': [tab(rows=[row(1, 'Bolt M8')])]})
        self.row('Bolt M8').wait_for()
        box = page.locator('.tabulator-row .cut').first.bounding_box()
        probe = page.evaluate("""() => { const one = document.createElement('span'); one.textContent = 'Bolt M8';
            one.style.whiteSpace = 'pre'; document.querySelector('.tabulator-row .first-text').append(one);
            const width = one.getBoundingClientRect().width; one.remove(); return width; }""")
        self.assertAlmostEqual(box['width'], probe, delta=2)

    def test_asked_at_the_press_it_opens_at_the_release(self):
        # Linux and macOS ask for the menu as the button goes down, Windows as it comes up: here the first, on any OS.
        page = self.open()
        at = self.row('Item 2').bounding_box()
        x, y = at['x'] + 100, at['y'] + at['height'] / 2
        # The browser's own is not the one asked here.
        page.evaluate("""() => addEventListener('contextmenu', (event) => {
            if (event.isTrusted)
                event.stopImmediatePropagation();
        }, true)""")
        page.mouse.move(x, y)
        page.mouse.down(button='right')
        page.evaluate("""([x, y]) => document.elementFromPoint(x, y).dispatchEvent(new MouseEvent('contextmenu',
            { bubbles: true, cancelable: true, button: 2, buttons: 2, clientX: x, clientY: y }))""", [x, y])
        self.assertEqual(page.locator('.popup-menu').count(), 0)
        page.mouse.up(button='right')
        page.wait_for_selector('.popup-menu:popover-open')
        page.wait_for_timeout(200)
        self.assertEqual(page.locator('.popup-menu:popover-open').count(), 1)

    def test_the_one_picked_goes_to_the_server(self):
        page = self.open()
        last = self.row('Item 5').bounding_box()
        page.mouse.click(last['x'] + 100, last['y'] + last['height'] + 60, button='right')
        page.locator('.popup-menu button', has_text='Add').click()
        page.wait_for_function("window.fake.events(16).length === 1")
        self.assertEqual(self.sent(16)[0]['Args'], {'Id': 11})

    def test_with_none_offered_it_stays_the_browser_s(self):
        page = self.start({'tabs': [tab()]})
        self.row('Item 1').click(button='right')
        page.wait_for_timeout(100)
        self.assertEqual(page.locator('.popup-menu').count(), 0)


class Lines(PageTest):
    def test_the_header_takes_the_lines_its_table_says(self):
        page = self.start({'tabs': [tab(headerHeight=3)]})
        self.row('Item 1').wait_for()
        high = page.locator('.tabulator-header').bounding_box()['height']
        self.assertGreaterEqual(high, 3 * 16)

    def test_the_footer_takes_the_lines_its_table_says(self):
        page = self.start({'tabs': [tab(columns=FOOTERS, footer=True, footerHeight=2)]})
        self.row('Item 1').wait_for()
        page.wait_for_selector('.column-footer')
        self.assertGreaterEqual(page.locator('.column-footer').first.bounding_box()['height'], 2 * 16)

    def test_an_empty_row_has_its_cells_a_line_high(self):
        page = self.start({'tabs': [tab(rows=[row(1, 'Item 1', '10'), row(2, '', '')])]})
        self.row('Item 1').wait_for()
        heights = page.evaluate("""() => [...document.querySelectorAll('.tabulator-tableholder .tabulator-row')].map((row) =>
            [...row.querySelectorAll('.tabulator-cell')].map((cell) => Math.round(cell.getBoundingClientRect().height)))""")
        self.assertEqual(heights[1], heights[0])


class GridLines(PageTest):
    """A table's lines between the rows (HorizontalLines) and between the columns (VerticalLines)."""

    def lines(self, page):
        return page.locator('.tabulator-tableholder .tabulator-row').first.evaluate(
            """(row) => {
                const cell = row.querySelector('.tabulator-cell');
                return [getComputedStyle(row).borderBottomColor, getComputedStyle(cell).borderRightColor];
            }""")

    def test_both_are_drawn_unless_the_table_says_otherwise(self):
        page = self.start({'tabs': [tab()]})
        self.row('Item 1').wait_for()
        under, between = self.lines(page)
        self.assertNotEqual(under, 'rgba(0, 0, 0, 0)')
        self.assertNotEqual(between, 'rgba(0, 0, 0, 0)')

    def test_off_between_the_rows_leaves_the_columns_lined(self):
        page = self.start({'tabs': [tab(node={'HorizontalLines': False})]})
        self.row('Item 1').wait_for()
        under, between = self.lines(page)
        self.assertEqual(under, 'rgba(0, 0, 0, 0)')
        self.assertNotEqual(between, 'rgba(0, 0, 0, 0)')

    def test_off_between_the_columns_leaves_the_rows_lined(self):
        page = self.start({'tabs': [tab(node={'VerticalLines': False})]})
        self.row('Item 1').wait_for()
        under, between = self.lines(page)
        self.assertNotEqual(under, 'rgba(0, 0, 0, 0)')
        self.assertEqual(between, 'rgba(0, 0, 0, 0)')

    def test_a_row_is_as_tall_without_its_line(self):
        self.start({'tabs': [tab()]})
        lined = self.row('Item 1').bounding_box()['height']
        self.context.close()
        self.start({'tabs': [tab(node={'HorizontalLines': False, 'VerticalLines': False})]})
        self.assertEqual(self.row('Item 1').bounding_box()['height'], lined)

    def test_the_footer_keeps_its_lines(self):
        page = self.start({'tabs': [tab(columns=FOOTERS, footer=True, node={'HorizontalLines': False, 'VerticalLines': False})]})
        self.row('Item 1').wait_for()
        page.wait_for_selector('.column-footer')
        between = page.locator('.tabulator-calcs .tabulator-cell').first.evaluate(
            '(cell) => getComputedStyle(cell).borderRightColor')
        self.assertNotEqual(between, 'rgba(0, 0, 0, 0)')

    def test_the_current_row_keeps_its_highlight(self):
        page = self.start({'tabs': [tab(node={'HorizontalLines': False, 'VerticalLines': False})]})
        self.row('Item 2').click()
        page.wait_for_selector('.current-row')
        marked = page.locator('.current-row').evaluate('(one) => getComputedStyle(one).backgroundColor')
        plain = self.row('Item 3').evaluate('(one) => getComputedStyle(one).backgroundColor')
        self.assertNotEqual(marked, plain)


class ColumnColours(PageTest):
    """A column's title in its own colour (HeaderColour). Its cells' colours come as their look (test_theme)."""

    def title_colour(self, page, text):
        return page.locator('.tabulator-col .column-header', has_text=text).first.evaluate(
            '(one) => getComputedStyle(one).color')

    def test_a_title_is_drawn_in_its_column_s_colour(self):
        columns = [column(NAME, 'Name', HeaderColour='200,0,0'), column(STOCK, 'Stock')]
        page = self.start({'tabs': [tab(columns=columns)]})
        self.row('Item 1').wait_for()
        self.assertEqual(self.title_colour(page, 'Name'), 'rgb(200, 0, 0)')
        self.assertNotEqual(self.title_colour(page, 'Stock'), 'rgb(200, 0, 0)')


class CellSelection(PageTest):
    def test_the_cell_is_marked_and_its_row_tinted(self):
        page = self.start({'tabs': [tab(selection=0)]})
        self.row('Item 2').locator('.tabulator-cell', has_text='20').click()
        page.wait_for_function("document.querySelector('.current-cell')?.textContent.trim() === '20'")
        self.assertEqual(page.locator('.current-cell').count(), 1)
        self.assertEqual(page.locator('.current-row').count(), 1)
        tinted = page.locator('.current-row').evaluate('(one) => getComputedStyle(one).backgroundColor')
        marked = page.locator('.current-cell').evaluate('(one) => getComputedStyle(one).backgroundColor')
        self.assertNotEqual(tinted, marked)

    def test_a_click_in_the_same_row_moves_the_cell_and_says_the_column(self):
        page = self.start({'tabs': [tab(selection=0)]})
        self.row('Item 2').locator('.tabulator-cell', has_text='Item 2').click()
        self.row('Item 2').locator('.tabulator-cell', has_text='20').click()
        page.wait_for_function("document.querySelector('.current-cell')?.textContent.trim() === '20'")
        self.assertEqual(page.locator('.current-row').count(), 1)
        page.locator('.command-bar wa-button', has_text='View mode').click()
        page.wait_for_function("window.fake.calls.some((call) => (call.params?.Pending ?? []).some((held) => held.Event === 12))")
        held = page.evaluate("window.fake.calls.flatMap((call) => call.params?.Pending ?? []).filter((one) => one.Event === 12).at(-1)")
        self.assertEqual(held['Args'], {'Row': 2, 'Column': STOCK})

    def test_the_arrows_move_the_cell_and_the_row(self):
        page = self.start({'tabs': [tab(selection=0)]})
        self.row('Item 2').locator('.tabulator-cell', has_text='Item 2').click()
        page.locator('oes-table .grid').focus()
        page.keyboard.press('ArrowRight')
        page.wait_for_function("document.querySelector('.current-cell')?.textContent.trim() === '20'")
        page.keyboard.press('ArrowDown')
        page.wait_for_function("document.querySelector('.current-cell')?.textContent.trim() === '30'")

    def test_the_server_s_column_is_marked(self):
        page = self.start({'tabs': [tab(selection=0, currentRow=3, currentColumn=STOCK)]})
        page.wait_for_function("document.querySelector('.current-cell')?.textContent.trim() === '30'", timeout=3000)
        self.assertEqual(page.locator('.current-row').count(), 1)

    def test_on_a_group_drawn_as_one_the_part_is_marked(self):
        columns = [group(9, 'Goods', [column(NAME, 'Name'), column(STOCK, 'Stock')], ONE_UNDER_ANOTHER)]
        page = self.start({'tabs': [tab(selection=0, columns=columns)]})
        self.row('Item 2').locator(f'[data-column="{STOCK}"]').click()
        page.wait_for_function("document.querySelector('.current-cell')?.textContent.trim() === '20'")


class CellEditor(PageTest):
    ROWS = [row(1, 'Bolt', '5', read_only=False), row(2, 'Nut', '7', read_only=False)]

    def open(self, text='Bolt', **extra):
        page = self.start({'tabs': [{'title': 'Document', 'fields': [{'id': 50, 'caption': 'Number', 'text': '1'}],
                                     'table': {'id': 1, 'viewMode': 2, 'selection': 1, 'rows': self.ROWS,
                                               'columns': [column(NAME, 'Name', **extra), column(STOCK, 'Stock')]}}]})
        self.row('Nut').wait_for()
        self.row('Bolt').locator('.tabulator-cell', has_text=text).dblclick()
        page.wait_for_selector('.tabulator-cell wa-input.cell-editor')
        page.wait_for_function("document.activeElement?.localName === 'wa-input'", timeout=3000)
        return page

    def test_is_the_field_s_editor_and_looks_it(self):
        page = self.open()
        look = """(field) => { const style = getComputedStyle(field); const base = field.shadowRoot.querySelector('[part~="base"]');
            const inner = getComputedStyle(base);
            return [field.getAttribute('size'), style.fontSize, inner.borderTopWidth, inner.borderTopStyle]; }"""
        self.assertEqual(page.locator('.tabulator-cell wa-input').evaluate(look), page.locator('oes-field wa-input').evaluate(look))

    def test_stands_inside_its_row(self):
        page = self.open()
        field = page.locator('.tabulator-cell wa-input').bounding_box()
        whole = self.row('Nut').bounding_box()
        self.assertLessEqual(field['height'], whole['height'])

    def test_has_the_column_s_buttons_as_a_field_has_them(self):
        page = self.open(ButtonOpen=True)
        shown = page.locator('.tabulator-cell wa-input .side-button:not([hidden])').evaluate_all(
            '(buttons) => buttons.map((one) => one.title)')
        self.assertEqual(shown, ['Select', 'Clear', 'Open'])

    def test_a_column_that_takes_no_typing_still_has_its_buttons(self):
        page = self.open(TexteditMode=False)
        self.assertEqual(page.locator('.tabulator-cell wa-input').evaluate('(field) => field.readonly'), True)
        self.assertEqual(page.locator('.tabulator-cell wa-input .side-button:not([hidden])').evaluate_all(
            '(buttons) => buttons.map((one) => one.title)'), ['Select', 'Clear'])

    def test_a_read_only_table_s_cell_is_entered_to_be_read(self):
        """Its text may be read whole and copied and what it refers to opened, and nothing is written (Max, 2026-12-29)."""
        page = self.start({'tabs': [{'title': 'Document', 'table': {'id': 1, 'viewMode': 2, 'selection': 0,
                                     'rows': [row(n, {'Text': name, 'ReadOnly': True}, {'Text': stock, 'ReadOnly': True}) for n, name, stock in ((1, 'Bolt', '5'), (2, 'Nut', '7'))],
                                     'columns': [column(NAME, 'Name', read_only=True, ButtonOpen=True), column(STOCK, 'Stock', read_only=True)]}}]})
        self.row('Nut').wait_for()
        self.row('Bolt').locator('.tabulator-cell', has_text='Bolt').dblclick()
        field = page.locator('.tabulator-cell wa-input.cell-editor')
        field.wait_for()
        self.assertEqual(field.evaluate('(one) => [one.readonly, one.value]'), [True, 'Bolt'])
        self.assertEqual(page.locator('.tabulator-cell wa-input .side-button:not([hidden])').evaluate_all(
            '(buttons) => buttons.map((one) => one.title)'), ['Open'])
        page.keyboard.type('X')
        page.keyboard.press('Enter')
        page.wait_for_function("document.querySelector('.tabulator-cell wa-input') === null")
        self.assertEqual(self.sent(INPUT) + self.sent(CHANGE), [])

    def test_a_second_click_on_the_cursor_s_cell_opens_it(self):
        page = self.start({'tabs': [tab(selection=0, rows=self.ROWS)]})
        cell = self.row('Bolt').locator('.tabulator-cell', has_text='Bolt')
        cell.click()
        page.wait_for_timeout(400)
        self.assertEqual(page.locator('.tabulator-cell wa-input').count(), 0)
        cell.click()
        page.wait_for_selector('.tabulator-cell wa-input.cell-editor')
        self.assertEqual(self.sent(OPEN), [])

    def test_a_click_in_the_editor_leaves_it_open(self):
        page = self.open()
        page.locator('.tabulator-cell wa-input').click()
        page.wait_for_timeout(250)
        page.locator('.tabulator-cell wa-input').dblclick()
        page.wait_for_timeout(250)
        self.assertEqual(page.locator('.tabulator-cell wa-input').count(), 1)
        self.assertEqual(self.sent(OPEN)[1:], [])

    def test_f2_opens_it_and_enter_gives_the_keys_back(self):
        page = self.start({'tabs': [tab(selection=1, rows=self.ROWS)]})
        self.row('Bolt').click()
        page.keyboard.press('F2')
        page.wait_for_selector('.tabulator-cell wa-input.cell-editor')
        page.wait_for_function("document.activeElement?.localName === 'wa-input'", timeout=3000)
        page.keyboard.press('Escape')
        page.wait_for_function("document.querySelector('.tabulator-cell wa-input') === null")
        page.keyboard.press('ArrowDown')
        page.wait_for_function("document.querySelector('.current-row')?.textContent.includes('Nut')")

    def test_a_cell_that_takes_no_editor_opens_none_in_another(self):
        """Picked cell by cell, the cell the person is on is the one meant: a double click, Enter and F2 on one that is not
        edited used to open the row's first and take the cursor there (Max, 2026-12-31). The arrows go to one that is."""
        page = self.start({'tabs': [{'title': 'Document', 'table': {'id': 1, 'viewMode': 2, 'selection': 0,
                                     'rows': [row(1, {'Text': 'Bolt', 'Value': {'t': 'string', 'v': 'Bolt'}}, {'Text': '5'})],
                                     'columns': [column(NAME, 'Name'), column(STOCK, 'Stock')]}}]})
        stock = self.row('Bolt').locator('.tabulator-cell').nth(1)
        stock.dblclick()
        for key in ('Enter', 'F2'):
            page.keyboard.press(key)
        page.wait_for_timeout(300)
        self.assertEqual(page.locator('.tabulator-cell wa-input').count(), 0)
        self.assertTrue(stock.evaluate("(cell) => cell.classList.contains('current-cell') || cell.querySelector('.current-cell') !== null"))
        page.keyboard.press('ArrowLeft')
        page.keyboard.press('F2')
        page.wait_for_selector('.tabulator-cell wa-input.cell-editor')
        self.assertEqual(self.edited(), 'first')

    def test_enter_on_a_row_opens_its_editor_and_activates_it(self):
        page = self.start({'tabs': [tab(selection=1, rows=self.ROWS)]})
        self.row('Bolt').click()
        page.keyboard.press('Enter')
        page.wait_for_selector('.tabulator-cell wa-input.cell-editor')
        page.wait_for_function('window.fake.events(7).length === 1')
        self.assertEqual(self.sent(OPEN)[0]['Args'], {'Row': 1})

    def edited(self):
        """The cell whose editor is open and takes the keys: its row's first cell and its column."""
        return self.page.wait_for_function("""() => { const field = document.activeElement; const cell = field?.classList.contains('cell-editor') ? field.closest('.tabulator-cell') : null;
            return cell === null ? null : cell.closest('.tabulator-row').querySelector('.tabulator-cell').querySelector('wa-input') === field ? 'first' : 'second'; }""",
                                          timeout=3000).json_value()

    def test_tab_goes_on_to_the_next_cell_and_the_next_row_and_back(self):
        """An invoice is filled by the keys: Tab takes what was typed and opens the next cell (Max, 2026-12-28)."""
        page = self.open()
        page.keyboard.type('X')
        page.keyboard.press('Tab')
        self.assertEqual(self.edited(), 'second')
        self.assertEqual(self.sent(CHANGE)[0]['Args'], {'Row': 1, 'Column': NAME, 'Text': 'X'})
        page.keyboard.press('Tab')
        page.wait_for_function("document.querySelector('.current-row wa-input.cell-editor') !== null && document.querySelector('.current-row').textContent.includes('7')")
        self.assertEqual(self.edited(), 'first')
        page.keyboard.press('Shift+Tab')
        page.wait_for_function("document.querySelector('.current-row wa-input.cell-editor') !== null && document.querySelector('.current-row').textContent.includes('Bolt')")
        self.assertEqual(self.edited(), 'second')

    def test_tab_past_the_last_cell_closes_the_editor_and_leaves_the_keys_to_the_table(self):
        page = self.open()
        for _ in range(4):
            page.keyboard.press('Tab')
            page.wait_for_timeout(120)
        self.assertEqual(page.locator('wa-input.cell-editor').count(), 0)
        page.keyboard.press('ArrowUp')
        page.wait_for_function("document.querySelector('.current-row')?.textContent.includes('Bolt')")

    def test_a_line_made_by_a_command_is_typed_into_at_once(self):
        """Insert makes a line and its first cell's editor is open in it: the name is typed with no other key (2026-12-28)."""
        page = self.start({'adds': {'id': 1, 'row': row(3, 'Screw', '9', read_only=False), 'column': NAME},
                           'tabs': [tab(selection=1, rows=self.ROWS, contextMenu=[{'Id': 1, 'Caption': 'Add', 'Enabled': True, 'Shortcut': 'Insert'},
                                                                                  {'Id': 4, 'Caption': 'Delete', 'Enabled': True, 'Shortcut': 'Delete'}])]})
        self.row('Bolt').click()
        page.keyboard.press('Insert')
        page.wait_for_function("document.querySelector('.current-row wa-input.cell-editor')?.value === 'Screw'")
        self.assertEqual(self.edited(), 'first')
        # A command after it that opens none opens none: the server's word of the last one is still there.
        page.keyboard.press('Escape')
        page.keyboard.press('Delete')
        page.wait_for_function('window.fake.events(16).length === 2')
        page.wait_for_timeout(300)
        self.assertEqual(page.locator('wa-input.cell-editor').count(), 0)

    def test_a_button_saved_off_is_not_shown(self):
        page = self.open(ButtonClear=False, ButtonSelect=False)
        self.assertEqual(page.locator('.tabulator-cell wa-input .side-button:not([hidden])').count(), 0)

    def test_enter_commits_what_was_typed(self):
        page = self.open()
        page.keyboard.type('Screw')
        page.keyboard.press('Enter')
        page.wait_for_function('window.fake.events(5).length === 1')
        self.assertEqual(self.sent(CHANGE)[0]['Args'], {'Row': 1, 'Column': NAME, 'Text': 'Screw'})
        self.assertEqual(page.locator('.tabulator-cell wa-input').count(), 0)

    def test_rows_read_anew_leave_the_open_editor_alone(self):
        page = self.open()
        page.keyboard.type('Scr')
        page.evaluate("""() => { window.fake.tab().table.version = 2; window.fake.push(); }""")
        page.wait_for_timeout(300)
        self.assertEqual(page.locator('.tabulator-cell wa-input.cell-editor').count(), 1)
        page.keyboard.type('ew')
        page.keyboard.press('Enter')
        page.wait_for_function('window.fake.events(5).length === 1')
        self.assertEqual(self.sent(CHANGE)[0]['Args'], {'Row': 1, 'Column': NAME, 'Text': 'Screw'})

    def test_rows_held_for_an_editor_are_read_as_it_closes(self):
        page = self.open()
        page.evaluate("""() => { window.fake.tab().table.version = 2; window.fake.push(); }""")
        page.wait_for_timeout(300)
        fetches = page.evaluate("window.fake.calls.filter((call) => call.method === 'fetch').length")
        page.keyboard.press('Escape')
        page.wait_for_function(f"window.fake.calls.filter((call) => call.method === 'fetch').length > {fetches}")

    def test_escape_lets_it_go(self):
        page = self.open()
        page.keyboard.type('Screw')
        page.keyboard.press('Escape')
        page.wait_for_function("document.querySelector('.tabulator-cell wa-input') === null")
        page.wait_for_timeout(100)
        self.assertEqual(self.sent(CHANGE), [])

    def test_leaving_it_commits(self):
        page = self.open()
        page.keyboard.type('Screw')
        self.row('Nut').locator('.tabulator-cell', has_text='7').click()
        page.wait_for_function('window.fake.events(5).length === 1')

    def test_a_button_lets_the_typing_go_and_asks_the_server(self):
        page = self.open()
        page.keyboard.type('Screw')
        page.locator('.tabulator-cell wa-input .side-button[title="Select"]').click()
        page.wait_for_function('window.fake.events(6).length === 1')
        self.assertEqual(self.sent(SELECT)[0]['Args'], {'Row': 1, 'Column': NAME})
        self.assertEqual(self.sent(CHANGE), [])


class ColumnViews(PageTest):
    """What a column's cells are for is its View (docs/private/form-column-view.md): typed into, a box, shown."""

    def paid(self, checked, read_only=False, **extra):
        """A table whose Stock column is a boolean 'Paid' of the given view."""
        page = self.start({'tabs': [tab(selection=1, columns=[column(NAME, 'Name'), column(STOCK, 'Paid', **extra)],
                                        rows=[row(1, 'Bolt', {'Text': 'Yes' if checked else 'No', 'Checked': checked},
                                                  read_only=read_only)])]})
        self.row('Bolt').wait_for()
        return page

    def test_a_flag_is_a_box_and_a_click_sends_toggle(self):
        page = self.paid(True, View=FLAG)
        box = self.row('Bolt').locator('input.cell-flag')
        self.assertTrue(box.is_checked())
        box.click()
        page.wait_for_function('(kind) => window.fake.events(kind).length === 1', arg=TOGGLE)
        self.assertEqual(self.sent(TOGGLE)[0]['Args'], {'Row': 1, 'Column': STOCK, 'Checked': False})
        self.assertTrue(box.is_checked(), 'the box shows the server\'s answer, not the click')

    def test_a_flag_whose_cell_takes_no_edit_sends_nothing(self):
        page = self.paid(False, read_only=True, View=FLAG)
        self.row('Bolt').locator('input.cell-flag').click()
        page.wait_for_timeout(300)
        self.assertEqual(self.sent(TOGGLE), [])

    def test_a_boolean_in_an_input_opens_a_box(self):
        page = self.paid(False)
        self.row('Bolt').locator(f'.tabulator-cell[tabulator-field="c{STOCK}"]').dblclick()
        page.wait_for_selector('.tabulator-cell input.cell-editor[type="checkbox"]')
        page.keyboard.press('Space')
        page.keyboard.press('Enter')
        page.wait_for_function('(kind) => window.fake.events(kind).length === 1', arg=TOGGLE)
        self.assertEqual(self.sent(TOGGLE)[0]['Args'], {'Row': 1, 'Column': STOCK, 'Checked': True})

    def test_a_label_opens_no_editor(self):
        page = self.start({'tabs': [tab(selection=1, columns=[column(NAME, 'Name', View=LABEL), column(STOCK, 'Stock', View=LABEL)],
                                        rows=[row(1, 'Bolt', '5', read_only=False)])]})
        self.row('Bolt').locator('.tabulator-cell', has_text='Bolt').dblclick()
        page.wait_for_timeout(300)
        self.assertEqual(page.locator('.cell-editor').count(), 0)


def align_of(page, text):
    """Where a cell's text stands, as the element that shows it is told."""
    return page.locator('.tabulator-cell', has_text=text).first.evaluate(
        "(cell) => [cell, ...cell.querySelectorAll('*')].map((one) => one.style.textAlign).find(Boolean) ?? ''")


class CellAlignment(PageTest):
    """A cell's alignment comes in its look - the conditional appearance's - beside a number the client places by itself
    (#261)."""

    def rows(self, **look):
        return [row(1, {'Text': 'Item 1', **look.get('name', {})}, {'Text': '10', 'Number': True, **look.get('stock', {})})]

    def test_a_number_with_nothing_said_stands_at_the_right(self):
        page = self.start({'tabs': [tab(rows=self.rows())]})
        self.row('Item 1').wait_for()
        self.assertEqual(align_of(page, '10'), 'right')

    def test_a_number_told_left_stands_at_the_left(self):
        page = self.start({'tabs': [tab(rows=self.rows(stock={'Align': 'Left'}))]})
        self.row('Item 1').wait_for()
        self.assertEqual(align_of(page, '10'), 'left')

    def test_a_text_told_center_stands_in_the_middle(self):
        page = self.start({'tabs': [tab(rows=self.rows(name={'Align': 'Center'}))]})
        self.row('Item 1').wait_for()
        self.assertEqual(align_of(page, 'Item 1'), 'center')


class RowsWithTheForm(PageTest):
    """A table's first rows come with its form, and the grid takes them before its page is on show: with no height there
    is nowhere to draw a row, so they are drawn once the table has one."""

    # The browser's first word on what is in sight, late as a form of many controls makes it: the page is shown before it.
    LATE_SIGHT = """(() => { const observe = IntersectionObserver.prototype.observe;
        IntersectionObserver.prototype.observe = function (one) { setTimeout(() => observe.call(this, one), 1000); }; })()"""

    def test_stand_on_a_page_shown_before_the_grid_looked_at_it(self):
        held = {'NodeType': 'Table', 'ControlId': 700, 'HorizontalStretch': 0, 'VerticalStretch': 0, 'Header': True,
                'HeaderHeight': 1, 'RowSelectionMode': 1, 'NodeChildren': [column(NAME, 'Name')],
                'State': {'ViewMode': 2, 'Version': 1, 'Stretch': 12, 'Rows': {'Begin': True, 'End': True, 'NodeChildren': [
                    {'NodeId': n, 'ReadOnly': True, 'NodeChildren': [{'NodeId': NAME, 'Text': f'Row {n}'}]}
                    for n in (1, 2, 3)]}}}
        pages = {'NodeType': 'Pages', 'ControlId': 900, 'State': {'ActivePage': 901, 'Stretch': 12}, 'NodeChildren': [
            {'NodeType': 'Page', 'ControlId': 901, 'Orient': 8, 'State': {'Title': 'Main'}, 'NodeChildren': []},
            {'NodeType': 'Page', 'ControlId': 902, 'Orient': 8, 'State': {'Title': 'Goods'}, 'NodeChildren': [held]}]}
        # The first document brings the notebook's own code in: the second's page is out of sight from the start.
        page = self.start({'tabs': [{'title': 'First', 'controls': [pages], 'table': table()}]},
                          before=lambda page: page.add_init_script(self.LATE_SIGHT))
        page.locator('wa-tab[panel="902"]').wait_for()
        page.evaluate('(one) => window.fake.open(one)', {'title': 'Second', 'controls': [pages], 'table': table()})
        second = page.locator('oes-table[data-control="700"]').nth(1)
        second.locator('.tabulator-tableholder').wait_for(state='attached')
        page.locator('wa-tab[panel="902"]').nth(1).click()
        page.wait_for_timeout(1500)
        self.assertEqual(second.locator('.tabulator-row').count(), 3)


class TabGoneBackTo(PageTest):
    """A list whose tab was behind another - a dialog it opened, closed, or a tab chosen and left - shows the rows it
    showed (#957). The browser puts its window back by itself; the grid's own watch over its size (autoResize) drew the
    rows anew out of sight and on show, and left the window at the top, where the list read the rows before it."""

    def first_shown(self):
        return self.page.evaluate("""() => {
            const holder = document.querySelector('oes-clientform:not([hidden]) .tabulator-tableholder');
            const top = holder.getBoundingClientRect().top;
            const row = [...holder.querySelectorAll('.tabulator-row')].find((one) => one.getBoundingClientRect().bottom > top + 1);
            return [row?.textContent.trim(), Math.round(row.getBoundingClientRect().top - top)];
        }""")

    def test_the_rows_on_show_stay_when_the_tab_is_come_back_to(self):
        page = self.start({'tabs': [tab('First', rows=[row(n, f'Item {n}') for n in range(1, 301)], currentRow=150)]})
        self.row('Item 150').wait_for()
        holder = page.locator('oes-clientform:not([hidden]) .tabulator-tableholder')
        holder.hover()
        page.mouse.wheel(0, 200)
        page.wait_for_timeout(500)
        shown = self.first_shown()
        page.evaluate("(tab) => window.fake.open(tab)", {'title': 'Second', 'table': table()})
        page.wait_for_function("document.querySelectorAll('.tab').length === 2")
        self.wait_rows(5)
        read = len(self.reads())
        page.locator('.tab', has_text='First').click()
        self.row('Item 150').wait_for(state='attached')
        page.wait_for_timeout(500)
        self.assertEqual(self.first_shown(), shown)
        self.assertEqual(self.reads()[read:], [], 'rows were read as the tab came back')


if __name__ == '__main__':
    unittest.main()
