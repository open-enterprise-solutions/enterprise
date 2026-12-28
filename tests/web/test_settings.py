"""A list's and a report's settings: the lines of a filter, a sort, a rule of appearance, the report's structure, the names kept
- in the table every form has, a cell edited as there."""
import unittest

from playwright.sync_api import expect

from harness import PageTest, tab
from test_button import png

SAVED_SETTINGS, LIST_SETTINGS, COMPOSER_SETTINGS, FIELD_CHOICE = 8, 11, 13, 22
BOOLEAN, NUMBER, DATE, STRING, CUSTOMER = ('134625395325936544', '104754294576172486', '95855587264049108',
                                           '125750747597698322', '900000000000000001')
VALUE_LIST = '194587978813636349'   # a list of values, packed as the engine's value list packs itself
USE, LEFT, COMPARISON, RIGHT = 1, 2, 3, 4
# The pictures of a field's Select and Clear (core/picturePredefined.h, Picture in pictures.js).
PICTURES = [{'id': '617745967297002885', 'png': png()}, {'id': '630791783177183604', 'png': png()},
            {'id': '641393234826830222', 'png': png()}]   # …and a plain field's


def field(number, name, kind, **qualifiers):
    return {'Id': number, 'Name': name, 'Presentation': name, 'Type': {'Types': [{'TypeId': kind}], **qualifiers}}


def condition(number, name, kind, value, comparison=0, text=''):
    return {'NodeType': 'CompositionFilterNode', 'Node': 0, 'Use': 1, 'Display': 0, 'Kind': comparison, 'LPath': name,
            'LText': name, 'LLeaf': number, 'RValue': {'t': kind, 'v': value}, 'RText': text}


FIELDS = {'NodeChildren': [field(1, 'Number', STRING), field(2, 'Date', DATE, DateFraction=1),
                           field(3, 'Amount', NUMBER, Precision=15, Scale=2), field(4, 'Posted', BOOLEAN),
                           field(5, 'Customer', CUSTOMER)]}


class ListSettings(PageTest):
    """A list's settings on show: the fields and the lines are a table each."""
    LINE_ROWS = 'wa-tab-panel[active] .settings-editor .tabulator-row'
    FIELD_ROWS = 'wa-tab-panel[active] .settings-fields .tabulator-row'

    def show(self, *lines, fields=FIELDS, **settings):
        page = self.start({'tabs': [tab()], 'pictures': PICTURES, 'request': {
            'Id': 50, 'Kind': LIST_SETTINGS, 'Fields': fields,
            'References': {'NodeChildren': [{'Type': CUSTOMER, 'Targets': [7], 'Value': {'t': CUSTOMER, 'v': ''}}]},
            'Settings': {'Filter': {'Kind': 0, 'NodeChildren': list(lines)}, **settings}}})
        page.wait_for_selector(self.LINE_ROWS)
        return page

    def line(self, text):
        return self.page.locator(self.LINE_ROWS, has_text=text)

    def cell(self, row, column):
        """A cell of the lines on show - the row by its place, the root the first."""
        return self.page.locator(self.LINE_ROWS).nth(row).locator(f'[data-column="{column}"]')

    def type_in(self, row, column, text):
        self.cell(row, column).dblclick()
        self.page.locator('.cell-editor:focus-within, .cell-editor:focus').wait_for()
        self.page.keyboard.press('Control+a')
        self.page.keyboard.type(text)
        self.page.keyboard.press('Enter')
        self.page.locator('.cell-editor').wait_for(state='detached')

    def pick_in(self, row, column, word):
        """A choice in a cell: a field from the tree of them, a word from its list."""
        self.cell(row, column).dblclick()
        self.page.locator('.cell-editor button[aria-label="Select"]').click()
        self.page.locator('.quick-choice button, .field-choice[open] .tabulator-row').get_by_text(word, exact=True).dblclick()
        self.page.locator('.field-choice').wait_for(state='detached')

    def kept(self):
        """The settings as OK hands them back."""
        self.page.locator('wa-dialog wa-button', has_text='OK').click()
        self.page.wait_for_function("window.fake.calls.some((call) => call.params?.Response?.Settings !== undefined)")
        return self.page.evaluate("window.fake.calls.find((call) => call.params?.Response?.Settings !== undefined).params.Response.Settings")


class Lines(ListSettings):
    def test_a_value_reads_as_its_type_keeps_it(self):
        self.show(condition(2, 'Date', DATE, '2026-12-27 10:05:00'), condition(3, 'Amount', NUMBER, 1500.5),
                  condition(4, 'Posted', BOOLEAN, True), condition(5, 'Customer', CUSTOMER, 'x', text='Olena'))
        self.assertEqual([self.cell(row, RIGHT).text_content() for row in range(1, 5)],
                         ['27.12.2026 10:05:00', '1500.50', '✓', 'Olena'])

    def test_a_number_and_a_date_are_typed_through_their_masks(self):
        self.show(condition(3, 'Amount', NUMBER, 0), condition(2, 'Date', DATE, '0001-01-01 00:00:00'))
        self.type_in(1, RIGHT, 'a25,5')
        expect(self.cell(1, RIGHT)).to_have_text('25.50')
        self.type_in(2, RIGHT, '31122026')
        expect(self.cell(2, RIGHT)).to_have_text('31.12.2026 00:00:00')
        lines = self.kept()['Filter']['NodeChildren']
        self.assertEqual([line['RValue']['v'] for line in lines], [25.5, '2026-12-31 00:00:00'])

    def test_escape_leaves_the_cell_as_it_was_and_the_window_up(self):
        page = self.show(condition(1, 'Number', STRING, 'A-1'))
        self.cell(1, RIGHT).dblclick()
        page.locator('.cell-editor').wait_for()
        page.keyboard.type('B')
        page.keyboard.press('Escape')
        page.locator('.cell-editor').wait_for(state='detached')
        expect(self.cell(1, RIGHT)).to_have_text('A-1')
        self.assertEqual(page.locator('wa-dialog[open]').count(), 1)

    def test_a_comparison_with_no_right_side_leaves_none(self):
        self.show(condition(1, 'Number', STRING, 'A-1'))
        self.pick_in(1, COMPARISON, 'Filled')
        expect(self.cell(1, RIGHT)).to_have_text('')
        self.assertEqual(self.kept()['Filter']['NodeChildren'][0]['Kind'], 9)

    def open_list(self, row):
        """The window of a condition's list, as the cell's Select opens it."""
        self.cell(row, RIGHT).dblclick()
        self.page.locator('.cell-editor button[aria-label="Select"]').click()
        window = self.page.locator('.value-list-window[open]')
        expect(window.locator('.settings-page')).to_be_visible()
        return window

    def test_a_comparison_with_a_list_is_edited_in_a_window_of_its_own(self):
        page = self.show(condition(1, 'Number', STRING, 'A-1'))
        # What one value was is the first of the list, each edited in the field every other value is.
        self.pick_in(1, COMPARISON, 'In list')
        expect(self.cell(1, RIGHT)).to_have_text('A-1')
        window = self.open_list(1)
        rows = window.locator('.tabulator-row')
        expect(rows).to_have_text(['A-1'])
        window.locator('wa-button[aria-label^="New item"]').click()
        expect(rows).to_have_count(2)
        rows.nth(1).locator('[data-column]').last.dblclick()
        page.locator('.cell-editor:focus-within, .cell-editor:focus').wait_for()
        page.keyboard.type('B-2')
        page.keyboard.press('Enter')
        expect(rows).to_have_text(['A-1', 'B-2'])
        window.locator('wa-button[aria-label^="Move up"]').click()
        expect(rows).to_have_text(['B-2', 'A-1'])
        window.locator('wa-button', has_text='OK').click()
        expect(self.cell(1, RIGHT)).to_have_text('B-2; A-1')
        line = self.kept()['Filter']['NodeChildren'][0]
        self.assertEqual((line['Kind'], line['RValue']['t'], line['RValue']['Presentation']), (7, VALUE_LIST, 'B-2; A-1'))
        self.assertEqual(line['RValue']['NodeChildren'], [{'t': STRING, 'v': 'B-2', 'Presentation': 'B-2'}, {'t': STRING, 'v': 'A-1', 'Presentation': 'A-1'}])

    def test_a_list_left_for_one_value_leaves_the_first(self):
        self.show(condition(1, 'Number', STRING, None, 11) | {'RValue': {'t': VALUE_LIST, 'Presentation': 'A-1; B-2', 'NodeChildren': [
            {'t': STRING, 'v': 'A-1', 'Presentation': 'A-1'}, {'t': STRING, 'v': 'B-2', 'Presentation': 'B-2'}]}})
        expect(self.cell(1, COMPARISON)).to_have_text('Not in list')
        expect(self.cell(1, RIGHT)).to_have_text('A-1; B-2')
        self.pick_in(1, COMPARISON, 'Not equal')
        expect(self.cell(1, RIGHT)).to_have_text('A-1')
        self.assertEqual(self.kept()['Filter']['NodeChildren'][0]['RValue'], {'t': STRING, 'v': 'A-1'})

    def test_a_list_closed_without_ok_stays_as_it_was(self):
        page = self.show(condition(1, 'Number', STRING, 'A-1', 7))   # one value under it - a list of one
        window = self.open_list(1)
        window.locator('wa-button[aria-label^="Delete"]').click()
        expect(window.locator('.tabulator-row')).to_have_count(0)
        page.keyboard.press('Escape')
        window.wait_for(state='detached')
        expect(self.cell(1, RIGHT)).to_have_text('A-1')

    def test_another_field_takes_its_types_own_empty(self):
        self.show(condition(1, 'Number', STRING, 'A-1'))
        self.pick_in(1, LEFT, 'Posted')
        line = self.kept()['Filter']['NodeChildren'][0]
        self.assertEqual((line['LPath'], line['RValue']), ('Posted', {'t': BOOLEAN, 'v': False}))

    def test_a_reference_opens_in_the_tree_a_field_is_chosen_from(self):
        page = self.show(condition(1, 'Number', STRING, 'A-1'))
        self.cell(1, LEFT).dblclick()
        page.locator('.cell-editor button[aria-label="Select"]').click()
        tree = page.locator('.field-choice[open] .tabulator-row')
        expect(page.locator('.field-choice[open] .current-row')).to_have_text('Number')   # the cursor on the one held
        tree.get_by_text('Customer', exact=True).dblclick()
        page.wait_for_function("window.fake.calls.some((call) => call.params?.Response?.Act === 1 && call.params.Response.Targets[0] === 7)")
        expect(page.locator('.field-choice[open]')).to_have_count(1)

    def test_the_tools_work_on_the_line_the_cursor_is_on(self):
        page = self.show(condition(1, 'Number', STRING, 'A-1'), condition(3, 'Amount', NUMBER, 1))
        self.cell(2, LEFT).click()
        page.keyboard.press('Control+Shift+ArrowUp')
        page.wait_for_function("document.querySelector('wa-tab-panel[active] .settings-editor .current-row').textContent.includes('Amount')")
        expect(self.cell(1, LEFT)).to_have_text('Amount')
        page.keyboard.press('Delete')
        self.line('Amount').wait_for(state='detached')
        self.assertEqual([line['LPath'] for line in self.kept()['Filter']['NodeChildren']], ['Number'])

    def test_a_group_folds_and_stays_folded(self):
        # The filter is a tree, open as it comes; a group the person folded is not opened by the next edit.
        group = {'NodeType': 'CompositionFilterNode', 'Node': 1, 'Use': 1, 'Display': 0, 'Kind': 1,
                 'NodeChildren': [condition(3, 'Amount', NUMBER, 1)]}
        page = self.show(condition(1, 'Number', STRING, 'A-1'), group)
        amount = self.line('Amount')
        amount.wait_for()
        self.cell(2, USE).locator('.expander').click()
        amount.wait_for(state='detached')
        self.type_in(1, RIGHT, 'A-2')
        self.line('A-2').wait_for()
        expect(amount).to_have_count(0)

    def test_a_tick_taken_off_is_kept(self):
        self.show(condition(1, 'Number', STRING, 'A-1'))
        self.cell(1, USE).locator('input').click()
        self.assertEqual(self.kept()['Filter']['NodeChildren'][0]['Use'], 0)

    def test_the_sort_goes_the_way_picked(self):
        page = self.show(Order={'NodeChildren': [{'NodeType': 'CompositionOrderLine', 'Field': 'Date', 'Ascending': 1}]})
        page.locator('wa-tab', has_text='Sort').click()
        self.line('Date').wait_for()
        self.pick_in(0, 3, 'Descending')
        self.assertEqual(self.kept()['Order']['NodeChildren'][0]['Ascending'], 0)

    def test_a_part_of_a_rule_opens_what_edits_it(self):
        page = self.show()
        page.locator('wa-tab', has_text='Conditional appearance').click()
        page.locator('wa-tab-panel[active] .settings-editor .command-bar wa-button[title^="New item"]').click()
        self.cell(0, 4).dblclick()
        # …a parameter a line: the value read and edited as any cell's, ticked as it is chosen.
        row = page.locator('.appearance-window[open] .tabulator-row', has_text='Horizontal alignment')
        row.locator('[data-column="3"]').dblclick()
        # Its buttons are drawn: the window had no pictures, and they stood there blank (Max, 2026-12-27).
        expect(page.locator('.cell-editor button:visible img')).to_have_count(2)
        page.locator('.cell-editor button[aria-label="Select"]').click()
        page.locator('.quick-choice button').get_by_text('Center', exact=True).click()
        row.get_by_text('Center').wait_for()
        expect(row.locator('input')).to_be_checked()
        font = page.locator('.appearance-window[open] .tabulator-row', has_text='Font')
        font.locator('[data-column="3"]').dblclick()
        page.locator('.cell-editor button[aria-label="Select"]').click()
        page.locator('.font-choice input[type="text"]').fill('Arial')
        page.keyboard.press('Enter')
        font.get_by_text('Arial, 9pt').wait_for()
        page.locator('.font-choice button', has_text='B').click()
        font.get_by_text('Arial, 9pt, Bold').wait_for()


class Fields(ListSettings):
    """The fields beside the lines: a tree, a reference opened on the fields of what it points at."""

    def field(self, text):
        return self.page.locator(self.FIELD_ROWS, has_text=text)

    def test_every_field_has_a_picture_one_named_with_none_behind_it_too(self):
        # The server names a predefined field's by an id nothing is drawn for: it stood with none (Max, 2026-12-27).
        page = self.show(fields={'NodeChildren': [{**field(1, 'Number', STRING), 'Picture': '0'},
                                                  {**field(2, 'Date', DATE), 'Picture': '42'}, field(3, 'Amount', NUMBER)]})
        self.field('Amount').wait_for()
        expect(page.locator(self.FIELD_ROWS + ' img')).to_have_count(3)

    def test_a_double_click_takes_a_field_in(self):
        self.show()
        self.field('Number').dblclick()
        self.line('Number').wait_for()
        self.assertEqual(self.rows_text('wa-tab-panel[active] .settings-editor'), ['▾Filter (And)', 'Number|Equal'])

    def test_a_field_dragged_onto_the_lines_joins_them(self):
        self.show()
        self.field('Amount').drag_to(self.page.locator('wa-tab-panel[active] .settings-editor oes-table'))
        self.line('Amount').wait_for()
        self.assertEqual(self.kept()['Filter']['NodeChildren'][0]['LPath'], 'Amount')

    def test_a_reference_opened_asks_for_its_fields_once(self):
        self.show()
        self.assertEqual(self.rows_text('wa-tab-panel[active] .settings-fields'), ['Number', 'Date', 'Amount', 'Posted', '▸Customer'])
        self.field('Customer').locator('.expander').click()
        self.page.wait_for_function("window.fake.calls.some((call) => call.params?.Response?.Targets !== undefined)")
        asked = self.page.evaluate("window.fake.calls.filter((call) => call.params?.Response?.Targets !== undefined).map((call) => call.params.Response.Targets)")
        self.assertEqual(asked, [[7]])


def level(name):
    return {'NodeType': 'CompositionLevel', 'LevelKind': 0,
            'Group': {'NodeChildren': [{'NodeType': 'CompositionGroupLine', 'Field': name, 'Kind': 0}]}}


class AFieldChosen(ListSettings):
    """The question FieldChoice: a field for a cell of a form, chosen from the tree alone."""
    def show(self, path=''):
        return self.start({'tabs': [tab()], 'pictures': PICTURES, 'request': {
            'Id': 50, 'Kind': FIELD_CHOICE, 'Fields': FIELDS, 'Path': path}})

    def answered(self):
        self.page.wait_for_function("window.fake.calls.some((call) => call.method === 'respond')")
        return self.page.evaluate("window.fake.calls.find((call) => call.method === 'respond').params.Response")

    def test_a_double_click_answers_with_the_field(self):
        self.show().locator('.field-choice[open] .tabulator-row', has_text='Amount').dblclick()
        self.assertEqual(self.answered()['Value'], {'t': '196320117812292885', 'p': 'Amount', 'n': 'Amount', 'l': 3})

    def test_ok_answers_with_the_one_held(self):
        self.show('Date').locator('wa-dialog[open] wa-button', has_text='OK').click()
        self.assertEqual(self.answered()['Value']['p'], 'Date')

    def test_closed_it_answers_with_none(self):
        self.show('Date').locator('wa-dialog[open] wa-button', has_text='Cancel').click()
        self.assertEqual(self.answered(), {})


class ReportSettings(PageTest):
    """The structure is a tree over the settings of the line it stands on, as the desktop's."""

    def show(self):
        page = self.start({'tabs': [tab()], 'pictures': PICTURES, 'request': {
            'Id': 50, 'Kind': COMPOSER_SETTINGS, 'Fields': FIELDS,
            'Composition': {'NodeChildren': [{'NodeType': 'CompositionParameter', 'Name': 'From', 'ForUser': 1,
                                              'Type': {'Types': [{'TypeId': DATE}]}}]},
            'Settings': {'Structure': {'NodeChildren': [
                {'NodeType': 'CompositionOutput', 'Name': 'Main', 'OutputKind': 1,
                 'Rows': {'NodeChildren': [level('Customer'), level('Number')]},
                 'Columns': {'NodeChildren': [level('Date')]}}]}}}})
        self.line('Report').wait_for()
        return page

    def line(self, text):
        return self.page.locator('.settings-structure .tabulator-row', has_text=text)

    def pages(self):
        """The tabs under the structure, and the one open."""
        self.page.wait_for_timeout(100)
        return self.page.evaluate("""[[...document.querySelectorAll('.settings-node wa-tab')].map((tab) => tab.textContent),
            document.querySelector('.settings-node wa-tab[active]')?.textContent]""")

    def test_the_structure_reads_as_the_tree_it_is(self):
        page = self.show()
        self.assertEqual(self.rows_text('.settings-structure'),
                         ['▾Report', '▾Table - Main', '▾Rows', '▾Grouping|Customer', 'Grouping|Number', '▾Columns', 'Grouping|Date'])
        expect(page.locator('.settings-structure input')).to_have_count(4)

    def test_the_page_a_line_alone_has_opens_as_it_comes_and_another_stays(self):
        page = self.show()
        names, active = self.pages()
        self.assertEqual((names[0], active), ('Parameters', 'Parameters'))
        self.line('Number').click()
        names, active = self.pages()
        self.assertEqual((names[0], active), ('Grouping', 'Grouping'))
        page.locator('.settings-node wa-tab', has_text='Sort').click()
        self.line('Date').click()
        self.assertEqual(self.pages()[1], 'Sort')
        self.assertIn('Grouping: Date', page.locator('.settings-header').text_content())

    def test_the_other_settings_are_edited_in_the_tables_cells(self):
        page = self.show()
        page.locator('.settings-node wa-tab', has_text='Other settings').click()
        row = lambda text: page.locator('wa-tab-panel[active] .tabulator-row', has=page.get_by_text(text, exact=True))
        row('Theme').locator('[data-column="3"]').dblclick()
        expect(page.locator('.cell-editor button:visible img')).to_have_count(2)
        page.locator('.cell-editor button[aria-label="Select"]').click()
        page.locator('.quick-choice button', has_text='Sea').click()
        row('Sea').wait_for()
        expect(row('Theme').locator('input')).to_be_checked()
        row('Title').locator('[data-column="3"]').dblclick()
        page.locator('.cell-editor').wait_for()
        page.keyboard.type('Profit')
        page.keyboard.press('Enter')
        row('Profit').wait_for()
        row('Theme').locator('[data-column="3"]').dblclick()
        page.locator('.cell-editor button[aria-label="Clear"]').click()
        page.wait_for_function("![...document.querySelectorAll('.settings-node .tabulator-row')].some((row) => row.textContent.includes('Sea'))")
        expect(row('Theme').locator('input')).not_to_be_checked()

    def test_a_line_is_ticked_off_and_deleted_with_those_under_it(self):
        page = self.show()
        self.line('Main').locator('input').click()
        self.line('Customer').click()
        page.locator('.settings-structure .command-bar wa-button[title^="Delete"]').click()
        self.line('Customer').wait_for(state='detached')
        expect(self.line('Number')).to_have_count(0)
        page.locator('wa-dialog wa-button', has_text='OK').click()
        page.wait_for_function("window.fake.calls.some((call) => call.params?.Response?.Settings !== undefined)")
        output = page.evaluate("window.fake.calls.find((call) => call.params?.Response?.Settings !== undefined).params.Response.Settings")[
            'Structure']['NodeChildren'][0]
        self.assertEqual(output['Use'], 0)
        self.assertNotIn('Rows', output)
        self.assertEqual(len(output['Columns']['NodeChildren']), 1)

    def test_the_sash_gives_the_structure_what_the_settings_lose(self):
        page = self.show()
        height = lambda: page.locator('.settings-structure').bounding_box()['height']
        before, sash = height(), page.locator('.settings-composer > .sash').bounding_box()
        page.mouse.move(sash['x'] + sash['width'] / 2, sash['y'] + sash['height'] / 2)
        page.mouse.down()
        page.mouse.move(sash['x'] + sash['width'] / 2, sash['y'] + sash['height'] / 2 - 40, steps=4)
        page.mouse.up()
        self.assertAlmostEqual(before - height(), 40, delta=2)


class SavedSettings(PageTest):
    def show(self):
        page = self.start({'tabs': [tab()], 'request': {
            'Id': 50, 'Kind': SAVED_SETTINGS, 'Mode': 1, 'Default': 'b',
            'NodeChildren': [{'Id': 'a', 'Caption': 'By month'}, {'Id': 'b', 'Caption': 'By warehouse'}]}})
        page.locator('.saved-settings .tabulator-row', has_text='By month').wait_for()
        return page

    def restored(self):
        self.page.wait_for_function("window.fake.calls.some((call) => call.params?.Response?.Act !== undefined)")
        return self.page.evaluate("window.fake.calls.find((call) => call.params?.Response?.Act !== undefined).params.Response")

    def test_nothing_is_done_until_a_name_is_taken(self):
        page = self.show()
        restore = page.locator('.saved-settings-buttons wa-button').first
        self.assertTrue(restore.evaluate('(button) => button.disabled'))
        page.locator('.saved-settings .tabulator-row', has_text='By month').click()
        self.assertFalse(restore.evaluate('(button) => button.disabled'))
        restore.click()
        self.assertEqual(self.restored(), {'Act': 2, 'Id': 'a'})

    def test_a_double_click_restores(self):
        page = self.show()
        page.locator('.saved-settings .tabulator-row', has_text='By warehouse').dblclick()
        self.assertEqual(self.restored(), {'Act': 2, 'Id': 'b'})

    def test_the_one_restored_on_open_is_bold(self):
        page = self.show()
        weights = page.evaluate("""[...document.querySelectorAll('.saved-settings .tabulator-row')]
            .map((row) => getComputedStyle(row.querySelector('[data-column]')).fontWeight)""")
        self.assertEqual(weights, ['400', '700'])


if __name__ == '__main__':
    unittest.main()
