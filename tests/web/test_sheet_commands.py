"""What is done with a sheet from the window: its menu and tools, the menu under the pointer, Undo, the zoom - and the draft
each change is made on, the sheet before it kept as it was."""
import unittest

from playwright.sync_api import expect

from harness import PageTest, tab
from test_printing import SHEET, sheet_tab

CHANGE = 5
CELLS = {'cells': [{'row': row, 'col': col, 'value': f'{row}.{col}', 'style': 0} for row in range(4) for col in range(3)],
         'styles': [{'textColour': '10,20,30'}]}

DRAFTED = """async ([sheet, does]) => {
    const { SheetDraft } = await import('/pub/src/spreadsheet/sheetDraft.js');
    const before = JSON.stringify(sheet);
    const draft = new SheetDraft(sheet);
    for (const [name, ...args] of does)
        draft[name](...args);
    return { sheet: draft.sheet, kept: JSON.stringify(sheet) === before };
}"""


def block(top, left, bottom, right):
    return {'top': top, 'left': left, 'bottom': bottom, 'right': right}


class ADraft(PageTest):
    def drafted(self, *does, sheet=None):
        drafted = self.start({'tabs': [tab()]}).evaluate(DRAFTED, [sheet or CELLS, list(does)])
        self.assertTrue(drafted['kept'], 'the sheet it is made over is not touched')
        self.cells = {(cell['row'], cell['col']): cell for cell in drafted['sheet']['cells']}
        return drafted['sheet']

    def test_merged_the_first_spans_and_each_other_points_back(self):
        self.drafted(['merge', block(1, 0, 2, 1)])
        spans = {at: (cell.get('rowSpan', 1), cell.get('colSpan', 1)) for at, cell in self.cells.items()}
        self.assertEqual([spans[at] for at in ((1, 0), (1, 1), (2, 0), (2, 1), (0, 0))], [(2, 2), (0, -1), (-1, 0), (-1, -1), (1, 1)])

    def test_merged_again_it_is_taken_apart(self):
        self.drafted(['merge', block(1, 0, 2, 1)], ['merge', block(1, 0, 2, 1)])
        self.assertFalse(any('rowSpan' in cell or 'colSpan' in cell for cell in self.cells.values()))

    def test_a_cell_written_keeps_its_look_as_its_own(self):
        self.drafted(['border', block(0, 0, 0, 0), ['left']])
        self.assertEqual((self.cells[0, 0]['textColour'], self.cells[0, 0]['left']['style']), ('10,20,30', 100))
        self.assertNotIn('style', self.cells[0, 0])

    def test_lines_round_a_block_and_round_each_cell_of_it(self):
        self.drafted(['border', block(0, 0, 1, 1), ['left', 'top', 'right', 'bottom']])
        self.assertEqual(sorted(side for side in ('left', 'top', 'right', 'bottom') if side in self.cells[0, 0]), ['left', 'top'])
        self.drafted(['border', block(0, 0, 1, 1), ['left', 'top', 'right', 'bottom'], {'each': True}])
        self.assertTrue(all(side in self.cells[1, 1] for side in ('left', 'top', 'right', 'bottom')))

    def test_a_break_goes_above_the_sheets_end(self):
        self.assertEqual(self.drafted(['addBreak', 'rows', 2, 3])['rows']['breaks'], [2, 3])
        self.assertEqual(self.drafted(['addBreak', 'rows', 3, 3])['rows']['breaks'], [3])
        self.assertEqual(self.drafted(['addBreak', 'rows', 2, 3], ['deleteBreak', 'rows', 2])['rows']['breaks'], [3])

    def test_rows_fold_under_the_one_before_them(self):
        groups = lambda *does: [(one['start'], one['end'], one['level']) for one in self.drafted(*does)['rows']['groups']]
        self.assertEqual(groups(['group', 'rows', 1, 3]), [(0, 0, 1), (1, 3, 2)])
        self.assertEqual(groups(['group', 'rows', 1, 3], ['ungroup', 'rows', 1, 3]), [], 'and the heading that folds nothing goes')

    def test_a_size_given_and_given_up(self):
        self.assertEqual(self.drafted(['setSize', 'cols', 0, 1, 90])['cols']['sizes'], [{'at': 0, 'size': 90}, {'at': 1, 'size': 90}])
        self.assertEqual(self.drafted(['setSize', 'cols', 0, 1, 90], ['setSize', 'cols', 0, 0])['cols']['sizes'], [{'at': 1, 'size': 90}])

    def test_a_drawing_has_a_name_of_its_own(self):
        names = [one['name'] for one in self.drafted(['addDrawing', 2, {'row': 1, 'col': 1}], ['addDrawing', 1, {'row': 0, 'col': 0}])['drawings']]
        self.assertEqual(names, ['D1', 'D2'])


class ASheetsCommands(PageTest):
    def show(self, read_only=False):
        page = self.start({'tabs': [sheet_tab(CELLS, ReadOnly=read_only, Headers=True)]})
        self.cell(0, 0).wait_for()
        return page

    def cell(self, row, col):
        return self.page.locator(f'.sheet td[data-row="{row}"][data-col="{col}"]')

    def take(self, first, last):
        self.cell(*first).click()
        self.cell(*last).click(modifiers=['Shift'])

    def changed(self, times):
        """The sheet the last change handed over."""
        self.page.wait_for_function('([kind, times]) => window.fake.events(kind).length === times', arg=[CHANGE, times])
        sent = self.sent(CHANGE)[-1]
        self.assertEqual(sent['Control'], SHEET)
        return sent['Args']['Sheet']

    def test_merged_by_its_menu_and_taken_back_by_undo(self):
        page = self.show()
        self.take((0, 0), (0, 1))
        self.menu_item('Spreadsheet', 'Merge cells').click()
        self.changed(1)
        expect(self.cell(0, 0)).to_have_attribute('colspan', '2')
        page.locator('.sheet-host').press('Control+z')
        self.assertFalse(any('colSpan' in cell for cell in self.changed(2)['cells']))
        expect(self.cell(0, 1)).to_have_text('0.1')
        self.menu_item('Edit', 'Redo').click()
        self.changed(3)
        expect(self.cell(0, 0)).to_have_attribute('colspan', '2')

    def test_delete_of_the_edit_menu_clears_the_cells(self):
        self.show()
        self.take((0, 0), (0, 1))
        self.menu_item('Edit', 'Delete').click()
        self.assertEqual({(cell['row'], cell['col']) for cell in self.changed(1)['cells'] if cell['row'] == 0}, {(0, 2)})

    def test_the_menu_under_the_pointer_edits_as_the_edit_menu(self):
        page = self.show()
        page.context.grant_permissions(['clipboard-read', 'clipboard-write'])

        def pick(row, col, title):
            self.cell(row, col).click(button='right')
            page.locator('.popup-menu button', has_text=title).click()

        pick(0, 0, 'Copy')
        pick(1, 1, 'Paste')
        self.changed(1)
        expect(self.cell(1, 1)).to_have_text('0.0')
        pick(1, 1, 'Delete')
        self.changed(2)
        expect(self.cell(1, 1)).to_have_text('')

    def test_a_text_typed_is_undone_too(self):
        page = self.show()
        self.cell(1, 1).click()
        page.keyboard.type('new')
        page.keyboard.press('Enter')
        self.changed(1)
        page.locator('.sheet-host').press('Control+z')
        self.changed(2)
        expect(self.cell(1, 1)).to_have_text('1.1')

    def test_only_read_it_offers_nothing_that_changes_it(self):
        self.show(read_only=True)
        disabled = lambda title: self.menu_entry('Spreadsheet', title).evaluate("(one) => one.hasAttribute('disabled')")
        self.assertEqual((disabled('Merge cells'), disabled('Show headers'), disabled('Editable')), (True, False, True))

    def test_the_person_may_put_the_editing_out(self):
        self.show()
        self.menu_item('Spreadsheet', 'Editable').click()
        self.page.wait_for_function("!document.querySelector('.sheet').classList.contains('editable')")
        self.assertTrue(self.menu_entry('Spreadsheet', 'Merge cells').evaluate("(one) => one.hasAttribute('disabled')"))

    def test_a_columns_label_offers_its_width(self):
        page = self.show()
        page.locator('.sheet th.label[data-col="1"]').click(button='right')
        page.locator('.popup-menu button', has_text='Column width...').click()
        field = page.locator('.size-window input[type=number]')
        expect(field).to_have_value('70')
        field.fill('120')
        page.locator('.size-window wa-button', has_text='OK').click()
        self.assertEqual(self.changed(1)['cols']['sizes'], [{'at': 1, 'size': 120}])

    def test_the_cells_taken_look_as_their_properties_say(self):
        page = self.show()
        self.take((0, 0), (1, 1))
        self.cell(0, 0).click(button='right')
        page.locator('.popup-menu button', has_text='Properties').click()
        line = lambda title: page.locator('.cell-properties .property', has_text=title)
        expect(line('Name').locator('input')).to_have_value('R1C1:R2C2')
        page.locator('.cell-properties .property', has=page.get_by_text('Horizontal', exact=True)).first.locator('select').select_option('Right')
        page.locator('.cell-properties wa-button', has_text='OK').click()
        aligned = {(cell['row'], cell['col']) for cell in self.changed(1)['cells'] if cell.get('alignHorz') == 0x200}
        self.assertEqual(aligned, {(0, 0), (0, 1), (1, 0), (1, 1)})
        self.assertEqual(self.cell(1, 1).evaluate('(cell) => cell.style.textAlign'), 'right')

    def test_a_columns_edge_is_dragged(self):
        page = self.show()
        label = page.locator('.sheet th.label[data-col="1"]').bounding_box()
        page.mouse.move(label['x'] + label['width'] - 2, label['y'] + 5)
        page.mouse.down()
        page.mouse.move(label['x'] + label['width'] + 38, label['y'] + 5)
        page.mouse.up()
        self.assertEqual(self.changed(1)['cols']['sizes'], [{'at': 1, 'size': 110}])

    def test_the_labels_are_shown_or_not_and_the_sheet_zoomed(self):
        page = self.show()
        self.menu_item('Spreadsheet', 'Show headers').click()
        expect(page.locator('.sheet')).to_have_class('sheet bare editable')
        page.locator('.toolbar select').select_option('150%')
        self.assertEqual(page.locator('.sheet-host').evaluate('(host) => host.style.zoom'), '1.5')

    def test_a_drawing_is_moved_sized_and_deleted(self):
        drawn = {**CELLS, 'drawings': [{'name': 'D1', 'type': 2, 'from': {'row': 1, 'col': 1}, 'to': {'row': 3, 'col': 2},
                                        'border': {'style': 100, 'width': 1, 'colour': '0,0,0'}, 'content': {}}]}
        page = self.start({'tabs': [sheet_tab(drawn, ReadOnly=False)]})
        drawing = page.locator('.sheet .drawing')
        drawing.wait_for()
        width = self.cell(0, 0).bounding_box()['width']

        def drag(from_x, from_y, by_x, by_y):
            box = drawing.bounding_box()
            x, y = box['x'] + box['width'] * from_x, box['y'] + box['height'] * from_y
            page.mouse.move(x, y)
            page.mouse.down()
            page.mouse.move(x + by_x, y + by_y, steps=3)
            page.mouse.up()

        drag(0.5, 0.5, width, 0)
        moved = self.changed(1)['drawings'][0]
        self.assertEqual((moved['from']['col'], moved['to']['col'], moved['from']['row']), (2, 3, 1))
        drag(1, 0.5, -30, 0)
        sized = self.changed(2)['drawings'][0]
        self.assertEqual((sized['from']['col'], sized['to']['col'], sized['to']['colOffset']), (2, 2, 40))
        page.locator('.sheet-host').press('Delete')
        self.assertEqual(self.changed(3)['drawings'], [])

    def test_the_menu_is_of_the_sheet_on_show(self):
        # Two sheets alike have menus alike: the second's items acted on the first.
        page = self.start({'tabs': [sheet_tab(CELLS, Headers=True), {**sheet_tab(CELLS, Headers=True), 'title': 'Second'}]})
        self.cell(0, 0).first.wait_for()
        page.locator('.tabs .tab', has_text='Second').click()
        # …drawn out of sight while the first is still up
        expect(page.locator('.tabs .tab[aria-selected="true"]')).to_have_attribute('title', 'Second')
        second = page.locator('oes-clientform:not([hidden]) .sheet')
        expect(second).to_have_count(1)
        self.menu_item('Spreadsheet', 'Show headers').click()
        expect(second).to_have_class('sheet bare')

    def test_no_sheet_no_menu_of_it(self):
        page = self.start({'tabs': [tab()]})
        self.row('Item 1').wait_for()
        self.assertEqual(page.locator('.menu wa-button', has_text='Spreadsheet').count(), 0)


if __name__ == '__main__':
    unittest.main()
