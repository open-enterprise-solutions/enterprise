"""What stands beside the form of an object, a page each in its tab: the strip over it, and the tabs that leave a page out."""
import unittest

from harness import PageTest, row, tab

PAGE = 10
FILES, REPORT = 1500, 1501


def pages(enabled=True):
    return [{'title': 'Main'},
            {'page': FILES, 'title': 'Files', 'enabled': enabled, 'opens': tab('Files of the sale', rows=[row(1, 'contract.pdf')])},
            {'page': REPORT, 'title': 'Debt', 'enabled': enabled, 'opens': tab('Debt', rows=[row(1, 'Owes 100')])}]


def sale(**extra):
    return {**tab('Sale 396', rows=[row(1, 'Coffee')]), 'pages': pages(), **extra}


class FormPages(PageTest):
    def strip(self):
        return self.page.locator('.form-pages button:visible')

    def on_show(self):
        return self.page.locator('.form-pages button[aria-selected="true"]').inner_text()

    def tabs(self):
        return self.page.locator('.client-window > .tabs .tab > span').all_inner_texts()

    def pick(self, title, line):
        self.strip().filter(has_text=title).click()
        self.row(line).wait_for()

    def test_a_form_with_none_has_no_strip(self):
        self.start({'tabs': [tab()]})
        self.assertEqual(self.strip().count(), 0)

    def test_the_strip_names_the_form_and_what_stands_beside_it(self):
        self.start({'tabs': [sale()]})
        self.row('Coffee').wait_for()
        self.assertEqual(self.strip().all_inner_texts(), ['Main', 'Files', 'Debt'])
        self.assertEqual(self.on_show(), 'Main')

    def test_a_page_opens_in_the_forms_tab(self):
        self.start({'tabs': [sale()]})
        self.pick('Files', 'contract.pdf')
        self.assertEqual([(sent['Tab'], sent['Args']) for sent in self.sent(PAGE)], [(1, {'Page': FILES})])
        self.assertEqual(self.on_show(), 'Files')
        self.assertEqual(self.tabs(), ['Sale 396'])
        self.assertEqual(self.page.locator('.tabs .tab[aria-selected="true"]').count(), 1)

    def test_the_form_is_a_press_away_and_the_page_stays_open(self):
        self.start({'tabs': [sale()]})
        self.pick('Files', 'contract.pdf')
        self.pick('Main', 'Coffee')
        self.assertEqual(self.on_show(), 'Main')
        self.pick('Files', 'contract.pdf')
        self.assertEqual(self.page.evaluate('window.fake.tabs.length'), 2)

    def test_a_tab_comes_back_on_the_page_it_was_left_on(self):
        self.start({'tabs': [sale(id=1), {**tab('Goods', rows=[row(1, 'Tea')]), 'id': 2}]})
        self.page.locator('.tabs .tab', has_text='Sale').click()
        self.row('Coffee').wait_for()
        self.pick('Debt', 'Owes 100')
        self.page.locator('.tabs .tab', has_text='Goods').click()
        self.row('Tea').wait_for()
        self.assertEqual(self.strip().count(), 0)
        self.page.locator('.tabs .tab', has_text='Sale').click()
        self.row('Owes 100').wait_for()
        self.assertEqual(self.on_show(), 'Debt')

    def test_the_next_tab_passes_a_page_by(self):
        self.start({'tabs': [sale(id=1), {**tab('Goods', rows=[row(1, 'Tea')]), 'id': 2}]})
        self.page.locator('.tabs .tab', has_text='Sale').click()
        self.pick('Files', 'contract.pdf')
        self.menu_item('Window', 'Next').click()
        self.row('Tea').wait_for()
        self.menu_item('Window', 'Next').click()
        self.row('contract.pdf').wait_for()

    def test_nothing_stands_beside_an_object_not_written(self):
        self.start({'tabs': [{**sale(), 'pages': pages(enabled=False)}]})
        self.row('Coffee').wait_for()
        self.assertTrue(self.strip().filter(has_text='Files').is_disabled())
        self.assertTrue(self.strip().filter(has_text='Main').is_enabled())


if __name__ == '__main__':
    unittest.main()
