"""The windows that show a tree - All functions, Change form: the table every form has, as a tree."""
import unittest

from harness import PageTest, tab

FUNCTIONS, FORM_EDITOR = 1, 10


class AllFunctions(PageTest):
    def show(self, **how):
        page = self.start({'tabs': [tab()], 'menu': {'NodeChildren': [
            {'Title': 'Operations', 'NodeChildren': [{'Title': 'All functions', 'Schema': FUNCTIONS}]}]},
            'schemas': {str(FUNCTIONS): {'Groups': {'NodeChildren': [
                {'Title': 'Catalogs', 'NodeChildren': [{'Title': 'Goods', 'Item': 7}, {'Title': 'Warehouses', 'Item': 8}]},
                {'Title': 'Documents', 'NodeChildren': [{'Title': 'Sale', 'Item': 9}]},
                {'Title': 'Reports', 'NodeChildren': []}]}}}}, **how)
        page.locator('.menu wa-button', has_text='Operations').click()
        page.locator('wa-dropdown-item', has_text='All functions').click()
        self.line('Sale').wait_for()
        return page

    def line(self, text):
        return self.page.locator('.functions .tabulator-row', has_text=text)

    def opened(self):
        return self.page.evaluate("window.fake.calls.filter((call) => call.params?.Schema === 1 && call.params.Command === 1).map((call) => call.params.Args)")

    def test_every_kind_is_open_on_its_objects_and_an_empty_one_left_out(self):
        self.show()
        self.assertEqual(self.rows_text('.functions'), ['▾Catalogs', 'Goods', 'Warehouses', '▾Documents', 'Sale'])

    def test_a_narrow_window_shows_them_too(self):
        # Its one column asks for more than there is: folded, there was no row to see.
        page = self.show(before=lambda page: page.set_viewport_size({'width': 390, 'height': 780}))
        self.assertTrue(self.line('Sale').is_visible())
        holder = page.locator('.functions .tabulator-tableholder').first
        self.assertEqual(holder.evaluate('(one) => one.scrollWidth - one.clientWidth'), 0)

    def test_the_search_narrows_it(self):
        page = self.show()
        page.locator('.functions wa-input').click()
        page.keyboard.type('ware')
        self.line('Goods').wait_for(state='detached')
        self.assertEqual(self.rows_text('.functions'), ['▾Catalogs', 'Warehouses'])
        page.keyboard.type('x')
        page.locator('.functions .nothing-found').wait_for()

    def test_a_double_click_opens_the_object_and_a_kind_opens_nothing(self):
        page = self.show()
        self.line('Documents').dblclick()
        self.assertEqual(self.opened(), [])
        self.line('Sale').dblclick()
        page.wait_for_selector('.functions', state='detached')
        self.assertEqual(self.opened(), [{'Item': 9, 'Type': 100}])


class ChangeForm(PageTest):
    def show(self):
        page = self.start({'tabs': [tab()], 'request': {
            'Id': 50, 'Kind': FORM_EDITOR, 'HasSetting': False, 'Classes': {'NodeChildren': []}, 'Controls': {'NodeChildren': []}}})
        page.locator('.form-editor .tabulator-row').first.wait_for()
        return page

    def test_the_forms_controls_are_the_tree_and_the_one_taken_moves(self):
        page = self.show()
        rows = self.rows_text('.form-editor')
        self.assertTrue(rows[0].startswith('▾'), rows)
        inner = [row for row in rows if not row.startswith(('▾', '▸'))]
        self.assertGreaterEqual(len(inner), 2, rows)
        page.locator('.form-editor .tabulator-row', has_text=inner[1]).last.click()
        page.keyboard.press('Alt+ArrowUp')
        page.wait_for_timeout(100)
        moved = [row for row in self.rows_text('.form-editor') if not row.startswith(('▾', '▸'))]
        self.assertEqual(moved[:2], [inner[1], inner[0]])


if __name__ == '__main__':
    unittest.main()
