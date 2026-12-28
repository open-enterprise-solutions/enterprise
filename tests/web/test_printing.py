"""A sheet on paper - by its document's print parameters, as the desktop's printout lays it: the paper, the scale, the columns
past a page's width on pages of their own - and Page Setup, which sets them."""
import unittest

from playwright.sync_api import expect

from harness import PageTest, tab

SHEET = 40
PAGE_SETUP, PRINT = 19, 15
# The room a sheet takes, the width and the height, as the server decides (its State's Stretch, wx's numbers).
ROOM = 12
# ibPrintScale.
FIT_PAGE, FIT_WIDTH, PERCENT = 1, 2, 4

# Twenty columns of 70: an A4's room, 190 mm, takes ten of them.
WIDE = {'cells': [{'row': row, 'col': col, 'value': f'{row}.{col}'} for row in range(3) for col in range(20)],
        'cols': {'sizes': [{'at': col, 'size': 70} for col in range(20)]}}

LAID = """async ([sheet, parameters]) => {
    const { SheetPrintout } = await import('/pub/src/spreadsheet/sheetPrintout.js');
    const printout = new SheetPrintout(sheet, parameters, () => '');
    printout.element.className = 'on-paper';
    document.body.append(printout.element);
    printout.layOut();
    const bands = [...printout.element.querySelectorAll('.print-band')];
    return { page: printout.element.querySelector('style').textContent, scale: Number(bands[0].style.zoom), bands: bands.length,
        columns: printout.bands(printout.room.width / printout.scale()),
        rows: bands[0].querySelectorAll('td[data-col="0"]').length };
}"""


def sheet_tab(sheet=None, **state):
    return {**tab('Report'), 'sheets': {str(SHEET): sheet or WIDE}, 'controls': [{'NodeType': 'Spreadsheet', 'ControlId': SHEET,
            'State': {'Version': 1, 'ReadOnly': True, 'Stretch': ROOM, **state}}]}


class SheetOnPaper(PageTest):
    def laid(self, sheet=None, **parameters):
        return self.start({'tabs': [tab()]}).evaluate(LAID, [sheet or WIDE, parameters])

    def test_the_paper_is_the_documents_turned_as_it_says(self):
        self.assertIn('size: 210mm 297mm; margin: 10mm 10mm 10mm 10mm', self.laid()['page'])
        self.assertIn('size: 420mm 297mm; margin: 5mm 10mm 10mm 20mm',
                      self.laid(pageWidth=297, pageHeight=420, orientation=1, marginTop=5, marginLeft=20)['page'])

    def test_columns_past_the_page_go_onto_the_next_one(self):
        laid = self.laid()
        self.assertEqual((laid['scale'], laid['columns'], laid['bands']), (1, [[0, 10], [10, 20]], 2))

    def test_a_page_does_not_start_inside_a_merged_cell(self):
        merged = {**WIDE, 'cells': WIDE['cells'] + [{'row': 3, 'col': 8, 'value': 'both', 'colSpan': 4}]}
        self.assertEqual(self.laid(merged)['columns'], [[0, 8], [8, 18], [18, 20]])

    def test_a_break_of_the_sheets_own_starts_a_page_and_its_end_does_not(self):
        broken = {**WIDE, 'cols': {**WIDE['cols'], 'breaks': [4, 19]}}
        self.assertEqual(self.laid(broken)['columns'], [[0, 4], [4, 14], [14, 20]])

    def test_a_fit_makes_it_smaller_and_never_larger(self):
        laid = self.laid(scale=FIT_WIDTH)
        self.assertAlmostEqual(laid['scale'], 190 / 25.4 * 96 / 1400, places=3)
        self.assertEqual(laid['columns'], [[0, 20]])
        small = {'cells': [{'row': 0, 'col': 0, 'value': 'a'}], 'cols': {'sizes': [{'at': 0, 'size': 70}]}}
        self.assertEqual(self.laid(small, scale=FIT_PAGE)['scale'], 1)

    def test_a_percent_is_as_it_is(self):
        self.assertEqual(self.laid(scale=PERCENT, scalePercent=50)['scale'], 0.5)

    def test_every_row_of_a_long_one_is_laid(self):
        long = {'cells': [{'row': row, 'col': 0, 'value': str(row)} for row in range(3000)], 'cols': {'sizes': [{'at': 0, 'size': 70}]}}
        self.assertEqual(self.laid(long)['rows'], 3000)


class Printing(PageTest):
    def show(self, *tabs, **scenario):
        """The page with the browser's print dialog in the test's hands: what was on paper as it was asked."""
        return self.start({'tabs': list(tabs), **scenario}, before=lambda page: page.add_init_script("""
            window.papers = [];
            window.print = () => window.papers.push(document.querySelector('.on-paper')?.textContent ?? null);"""))

    def test_print_puts_the_sheet_on_paper_alone(self):
        page = self.show(sheet_tab(PrintParameters={'orientation': 1}))
        page.locator('.sheet td', has_text='0.0').first.wait_for()
        self.menu_item('File', 'Print...').click()
        page.wait_for_function('window.papers.length === 1')
        self.assertIn('297mm 210mm', page.evaluate('window.papers[0]'))
        self.assertIn('2.19', page.evaluate('window.papers[0]'))
        expect(page.locator('.on-paper')).to_have_count(0)

    def test_a_form_with_nothing_of_the_kind_is_printed_as_it_stands(self):
        page = self.show(tab())
        self.menu_item('File', 'Print...').click()
        page.wait_for_function('window.papers.length === 1')
        self.assertIsNone(page.evaluate('window.papers[0]'))

    def test_a_scripts_sheet_is_printed_on_its_own_paper_and_answered(self):
        page = self.show(tab(), request={'Id': 50, 'Kind': PRINT, 'Sheet': WIDE, 'PrintParameters': {'pageWidth': 80, 'pageHeight': 200}})
        page.wait_for_function("window.fake.calls.some((call) => call.method === 'respond')")
        self.assertIn('80mm 200mm', page.evaluate('window.papers[0]'))

    def test_page_setup_is_the_sheets(self):
        page = self.show(sheet_tab(PrintParameters={'marginLeft': 25}))
        page.locator('.sheet td', has_text='0.0').first.wait_for()
        self.menu_item('File', 'Page Setup...').click()
        fields = page.locator('.page-setup')
        expect(fields.get_by_label('Left margin, mm:')).to_have_value('25')
        fields.get_by_label('Paper:').select_option('A5')
        expect(fields.get_by_label('Width, mm:')).to_have_value('148')
        fields.get_by_label('Height, mm:').fill('300')
        expect(fields.get_by_label('Paper:')).to_have_value('Custom')
        fields.get_by_label('Orientation:').select_option('Landscape')
        page.locator('wa-dialog[open] wa-button', has_text='OK').click()
        page.wait_for_function('(kind) => window.fake.events(kind).length === 1', arg=PAGE_SETUP)
        sent = self.sent(PAGE_SETUP)[0]
        self.assertEqual(sent['Control'], SHEET)
        self.assertEqual({name: sent['Args']['PrintParameters'][name] for name in ('pageWidth', 'pageHeight', 'orientation', 'marginLeft')},
                         {'pageWidth': 148, 'pageHeight': 300, 'orientation': 1, 'marginLeft': 25})

    def test_page_setup_is_off_where_there_is_no_sheet(self):
        self.show(tab())
        self.assertTrue(self.menu_item('File', 'Page Setup...').evaluate("(one) => one.hasAttribute('disabled')"))


if __name__ == '__main__':
    unittest.main()
