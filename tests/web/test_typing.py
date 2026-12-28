"""A text being typed is offered what it may be, in a field and in a cell."""
import unittest

from harness import NAME, PageTest, column, row, table

# The events (ibProtocol::ibEvent::ibKind).
CHANGE, AUTO_COMPLETE = 5, 20
ITEMS = '.quick-choice button'
CELL = 'wa-input.cell-editor'


def field(subscribed=(AUTO_COMPLETE,)):
    return {'NodeType': 'Field', 'ControlId': 60, 'State': {'Caption': 'Customer', 'Text': '', 'Subscribed': list(subscribed)}}


def scenario(subscribed=(AUTO_COMPLETE,), columns=None):
    one = {'title': 'Document', 'controls': [field(subscribed)],
           'table': table(rows=[row(n, f'Item {n}', read_only=False) for n in (1, 2)], columns=columns)}
    return {'tabs': [one], 'completes': {'a': ['Acme', 'Apex'], 'ab': ['Abacus']}}


class Typing(PageTest):
    def type(self, text):
        self.page.locator('oes-field wa-input input').click()
        self.page.keyboard.type(text)

    def shown(self):
        self.page.wait_for_selector(ITEMS)
        return self.page.locator(ITEMS).all_inner_texts()

    def open_cell(self, text='Item 1'):
        self.row(text).locator('.tabulator-cell').first.dblclick()

    def test_a_text_typed_is_offered_what_it_may_be(self):
        page = self.start(scenario())
        self.type('a')
        self.assertEqual(self.shown(), ['Acme', 'Apex'])
        self.assertEqual(self.sent(AUTO_COMPLETE)[0]['Args'], {'Text': 'a'})
        self.assertTrue(page.evaluate("document.activeElement.closest('oes-field') !== null"), 'the text keeps the focus')
        page.keyboard.press('ArrowDown')
        page.keyboard.press('ArrowDown')
        page.keyboard.press('Enter')
        page.wait_for_function('window.fake.events(5).length === 1')
        self.assertEqual(self.sent(CHANGE)[0]['Args'], {'Text': 'a', 'Member': 1})
        self.assertEqual(page.locator(ITEMS).count(), 0)

    def test_what_was_said_is_not_said_again_as_the_field_is_left(self):
        page = self.start(scenario())
        self.type('a')
        self.shown()
        page.keyboard.press('ArrowDown')
        page.keyboard.press('Enter')
        page.wait_for_function('window.fake.events(5).length === 1')
        page.keyboard.press('Tab')
        page.wait_for_timeout(200)
        self.assertEqual(len(self.sent(CHANGE)), 1)

        page.locator('oes-field wa-input input').click()
        page.keyboard.type('b')
        page.keyboard.press('Tab')
        page.wait_for_function('window.fake.events(5).length === 2')
        self.assertIn('b', self.sent(CHANGE)[1]['Args']['Text'])

    def test_typed_on_the_list_is_the_new_text_s(self):
        page = self.start(scenario())
        self.type('a')
        self.shown()
        page.keyboard.type('b')
        page.wait_for_function("document.querySelector('.quick-choice button')?.textContent === 'Abacus'")
        page.keyboard.type('c')
        page.wait_for_function('window.fake.events(20).length === 3')
        self.assertEqual(page.locator(ITEMS).count(), 0)
        self.assertEqual([one['Args']['Text'] for one in self.sent(AUTO_COMPLETE)], ['a', 'ab', 'abc'])

    def test_keys_in_a_run_are_told_once(self):
        page = self.start(scenario())
        self.type('ab')
        self.assertEqual(self.shown(), ['Abacus'])
        self.assertEqual(len(self.sent(AUTO_COMPLETE)), 1)
        page.locator(ITEMS).click()
        page.wait_for_function('window.fake.events(5).length === 1')
        self.assertEqual(self.sent(CHANGE)[0]['Args'], {'Text': 'ab', 'Member': 0})

    def test_escape_closes_the_list_and_nothing_else(self):
        page = self.start(scenario())
        self.type('a')
        self.shown()
        page.keyboard.press('Escape')
        page.wait_for_selector(ITEMS, state='detached')
        page.wait_for_timeout(100)
        self.assertEqual(page.locator('.tabs .tab').count(), 1)
        self.assertEqual(self.sent(CHANGE), [])
        page.keyboard.press('Enter')
        page.wait_for_function('window.fake.events(5).length === 1')
        self.assertEqual(self.sent(CHANGE)[0]['Args'], {'Text': 'a'})

    def test_a_field_the_server_does_not_listen_to_tells_nothing(self):
        page = self.start(scenario(subscribed=()))
        self.type('a')
        page.wait_for_timeout(450)
        self.assertEqual(self.sent(AUTO_COMPLETE), [])

    def test_a_cell_is_offered_it_too(self):
        page = self.start(scenario(columns=[column(NAME, 'Name', state={'Subscribed': [AUTO_COMPLETE]})]))
        self.open_cell()
        page.wait_for_selector(CELL)
        page.keyboard.press('Control+KeyA')
        page.keyboard.type('a')
        self.assertEqual(self.shown(), ['Acme', 'Apex'])
        self.assertEqual(self.sent(AUTO_COMPLETE)[0]['Args'], {'Row': 1, 'Column': NAME, 'Text': 'a'})
        page.locator(ITEMS, has_text='Apex').click()
        page.wait_for_function('window.fake.events(5).length === 1')
        self.assertEqual(self.sent(CHANGE)[0]['Args'], {'Row': 1, 'Column': NAME, 'Member': 1, 'Text': 'a'})
        page.wait_for_selector(CELL, state='detached')


if __name__ == '__main__':
    unittest.main()
