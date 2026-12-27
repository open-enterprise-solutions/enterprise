"""The registration journal: its rows in the table every form has - read by pages, the cursor and its keys, an object opened."""
import unittest

from harness import PageTest

OPEN = 7


def entry(number, **extra):
    return {'Time': 1798400000000 - number * 60000, 'Level': 3, 'User': 'Admin', 'Source': 'document', 'Event': 'Write',
            'Message': f'Entry {number}', 'Ref': f'{number:08d}-0000', 'RefMeta': 5, **extra}


class AuditLog(PageTest):
    def show(self, count):
        page = self.start({'tabs': [{'title': 'Registration journal', 'journal': [entry(n) for n in range(count)]}]}, wait=False)
        page.wait_for_selector('.audit-log .tabulator-row')
        return page

    def row(self, page, text):
        return page.locator('.audit-log .tabulator-row', has_text=text)

    def current(self, page):
        return page.locator('.audit-log .tabulator-row.current-row').text_content()

    def test_an_entry_is_a_row(self):
        page = self.show(3)
        cells = self.row(page, 'Entry 1').locator('.tabulator-cell').all_text_contents()
        self.assertEqual([cell.strip() for cell in cells[1:]],
                         ['AUDIT', 'Admin', 'document', 'Write', 'Entry 1', '00000001...'])

    def test_read_on_as_the_person_goes_down(self):
        # 200 at a time from the server; the page draws those in sight.
        page = self.show(450)
        self.row(page, 'Entry 0').first.click()
        for _ in range(40):
            page.keyboard.press('PageDown')
            page.wait_for_timeout(30)
            if self.row(page, 'Entry 449').count() > 0:
                break
        self.row(page, 'Entry 449').wait_for()
        offsets = page.evaluate("window.fake.calls.filter((call) => call.method === 'fetch').map((call) => call.params.Request.Offset)")
        self.assertEqual(offsets[:3], [0, 200, 400])
        self.assertLess(page.locator('.audit-log .tabulator-row').count(), 120, 'all of them drawn at once')

    def test_the_arrows_move_the_cursor_as_in_any_table(self):
        page = self.show(5)
        self.row(page, 'Entry 1').click()
        page.keyboard.press('ArrowDown')
        self.assertIn('Entry 2', self.current(page))
        page.keyboard.press('Home')
        self.assertIn('Entry 0', self.current(page))

    def test_a_row_double_clicked_opens_its_object(self):
        page = self.show(3)
        self.row(page, 'Entry 2').dblclick()
        page.wait_for_function(f'window.fake.events({OPEN}).length > 0')
        self.assertEqual(page.evaluate(f'window.fake.events({OPEN}).at(-1).Args'), {'Ref': '00000002-0000', 'RefMeta': 5})

    def test_enter_opens_it_too(self):
        page = self.show(3)
        self.row(page, 'Entry 1').click()
        page.keyboard.press('Enter')
        page.wait_for_function(f'window.fake.events({OPEN}).length > 0')
        self.assertEqual(page.evaluate(f'window.fake.events({OPEN}).at(-1).Args.Ref'), '00000001-0000')

    def test_refresh_reads_it_from_the_top(self):
        page = self.show(3)
        page.evaluate("window.fake.tab().journal.unshift({ ...window.fake.tab().journal[0], Message: 'Entry new' })")
        page.locator('.audit-log-tools').get_by_title('Refresh').first.click()
        self.row(page, 'Entry new').wait_for()
        self.assertEqual(page.locator('.audit-log .tabulator-row').count(), 4)


if __name__ == '__main__':
    unittest.main()
