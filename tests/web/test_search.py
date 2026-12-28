"""The search field of a command bar: typed in letter by letter while the server's answers draw the bar anew."""
import unittest

from harness import PageTest, tab

# The client's event (ibEvent::ibKind) and a command of the table's bar.
SEARCH = 17
COPY = 701


class Search(PageTest):
    def start_list(self, **scenario):
        self.start({'tabs': [tab(search='', barEntries=[{'Id': COPY, 'Caption': 'Copy'}])],
                    'onSearch': {str(COPY): {'Enabled': False}}, **scenario})
        self.row('Item 1').wait_for()
        return self.page.locator('oes-table .command-bar wa-input.search input')

    def wait_bar_drawn(self):
        """The bar drawn anew after the first letter: Copy is off now."""
        self.page.locator('oes-table .command-bar wa-button[disabled]', has_text='Copy').wait_for()

    def test_the_letters_after_a_redraw_of_the_bar_are_typed_in_the_field(self):
        field = self.start_list()
        field.click()
        self.page.keyboard.type('N')
        self.wait_bar_drawn()
        self.page.keyboard.type('F-03')
        self.assertEqual(field.input_value(), 'NF-03')
        self.page.wait_for_function("window.fake.events(17).length === 2")
        self.assertEqual([one['Args']['Text'] for one in self.sent(SEARCH)], ['N', 'NF-03'], 'a word is looked for once, typed')

    def test_enter_looks_for_what_is_typed_at_once_and_once(self):
        field = self.start_list()
        field.click()
        self.page.keyboard.type('NF-03')
        self.page.keyboard.press('Enter')
        self.page.wait_for_function("window.fake.events(17).length === 1", timeout=250)
        self.page.wait_for_timeout(400)
        self.assertEqual([one['Args']['Text'] for one in self.sent(SEARCH)], ['NF-03'])

    def test_the_caret_stays_where_it_stood(self):
        field = self.start_list()
        field.click()
        self.page.evaluate("window.fake.latency = 200")
        self.page.keyboard.type('13')
        self.page.keyboard.press('ArrowLeft')
        self.wait_bar_drawn()
        self.page.keyboard.type('2')
        self.assertEqual(field.input_value(), '123')

    def test_the_field_stands_last_on_the_bar_after_a_redraw(self):
        field = self.start_list()
        field.click()
        self.page.keyboard.type('N')
        self.wait_bar_drawn()
        self.assertEqual(self.page.evaluate(
            "[...document.querySelector('oes-table .command-bar').children].map((one) => one.className || one.textContent.trim())"),
            ['View mode', 'Copy', 'overflow', 'search'])


if __name__ == '__main__':
    unittest.main()
