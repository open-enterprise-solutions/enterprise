"""A form is as dense as the thin client's on a desktop; a finger keeps its touch targets."""
import unittest

from harness import NAME, STOCK, PageTest, column, tab, table

FORM = {'tabs': [{'title': 'Document', 'fields': [{'id': 50, 'caption': 'Number', 'text': '1'}], 'table': table()}]}


def heights(page):
    return page.evaluate("""() => Object.fromEntries(Object.entries({
        field: 'oes-field wa-input', row: '.tabulator-tableholder .tabulator-row', header: '.tabulator-header',
        tool: 'oes-table .command-bar wa-button', bar: 'oes-table .command-bar', tab: '.tabs .tab', top: '.client-window > header',
      }).map(([name, selector]) => [name, Math.round(document.querySelector(selector).getBoundingClientRect().height)]))""")


class Desktop(PageTest):
    def test_the_controls_take_a_desktop_form_s_height(self):
        page = self.start(FORM)
        self.row('Item 1').wait_for()
        size = heights(page)
        # The header is a row: the thin client's 22 pixels and its rule.
        limits = {'field': 26, 'row': 27, 'header': 23, 'tool': 28, 'bar': 34, 'tab': 26, 'top': 28}
        self.assertEqual({name: size[name] for name in limits if size[name] > limits[name]}, {}, size)

    def test_a_field_is_not_cut(self):
        page = self.start(FORM)
        page.wait_for_function("document.querySelector('oes-field wa-input').value === '1'")
        fits = page.evaluate("""() => {
            const input = document.querySelector('oes-field wa-input').shadowRoot.querySelector('input');
            return input.scrollHeight <= input.clientHeight + 1 && input.clientHeight >= 14; }""")
        self.assertTrue(fits)


class Touch(PageTest):
    def test_a_finger_keeps_its_targets(self):
        page = self.start(FORM, touch=True)
        self.row('Item 1').wait_for()
        size = heights(page)
        self.assertGreaterEqual(size['row'], 44)
        self.assertGreaterEqual(size['tool'], 44)
        self.assertGreaterEqual(size['tab'], 44)


class Folded(PageTest):
    """A narrow window folds a table's columns under its rows, the last first."""

    def shown(self):
        return self.page.evaluate("""() => [...document.querySelectorAll('oes-table .tabulator-header .tabulator-col')]
            .filter((one) => one.offsetWidth > 0).map((one) => one.textContent.trim())""")

    def test_columns_said_anew_fold_from_the_last_too(self):
        columns = [{**column(number, name), 'Width': 150} for number, name in ((NAME, 'Name'), (STOCK, 'Stock'), (4, 'Price'), (5, 'Note'))]
        page = self.start({'tabs': [tab(columns=columns)]}, before=lambda page: page.set_viewport_size({'width': 390, 'height': 780}))
        self.row('Item 1').wait_for()
        self.assertEqual(self.shown(), ['Name', 'Stock'])
        page.evaluate("() => { window.fake.tab().table.columns[0].State.Caption = 'Title'; window.fake.push(); }")
        page.wait_for_function("document.querySelector('oes-table .tabulator-header').textContent.includes('Title')")
        self.assertEqual(self.shown(), ['Title', 'Stock'])

    def test_what_is_folded_under_a_row_is_the_rows_to_press(self):
        columns = [{**column(number, name), 'Width': 150} for number, name in ((NAME, 'Name'), (STOCK, 'Stock'), (4, 'Price'))]
        page = self.start({'tabs': [tab(columns=columns)]}, before=lambda page: page.set_viewport_size({'width': 390, 'height': 780}))
        self.row('Item 2').locator('.tabulator-responsive-collapse').dblclick()
        page.wait_for_function("document.querySelector('.current-row')?.textContent.includes('Item 2')")
        page.wait_for_function('window.fake.events(7).length === 1')

    def test_a_field_with_nothing_in_it_takes_no_line_of_the_card(self):
        columns = [{**column(number, name), 'Width': 150} for number, name in ((NAME, 'Name'), (STOCK, 'Stock'), (4, 'Price'), (5, 'Note'))]
        page = self.start({'tabs': [tab(columns=columns)]}, before=lambda page: page.set_viewport_size({'width': 390, 'height': 780}))
        self.row('Item 1').wait_for()
        lines = page.evaluate("""() => [...document.querySelectorAll('oes-table .tabulator-responsive-collapse tr')]
            .map((one) => [one.lastElementChild.textContent.trim() !== '', one.offsetHeight > 0])""")
        self.assertTrue(lines)
        for holds, stands in lines:
            self.assertEqual(holds, stands)


if __name__ == '__main__':
    unittest.main()
