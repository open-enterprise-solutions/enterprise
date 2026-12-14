"""A notebook's pages: what the person is doing on one outlives the server's answers, and the pages keep their order."""
import unittest

from harness import PageTest, table


def page_of(control_id, title, *controls, **state):
    return {'NodeType': 'Page', 'ControlId': control_id, 'Orient': 8, 'State': {'Title': title, **state},
            'NodeChildren': list(controls)}


def field(control_id, caption):
    return {'NodeType': 'Field', 'ControlId': control_id, 'HorizontalStretch': 0, 'VerticalStretch': 0,
            'State': {'Caption': caption, 'Text': ''}}


class Pages(PageTest):
    def open(self):
        pages = {'NodeType': 'Pages', 'ControlId': 900, 'State': {'ActivePage': 901, 'Stretch': 12}, 'NodeChildren': [
            page_of(901, 'Main', field(611, 'Number')), page_of(902, 'Goods'), page_of(903, 'Notes')]}
        page = self.start({'tabs': [{'title': 'Document', 'controls': [pages], 'table': table()}]})
        page.locator('oes-field[data-control="611"] wa-input').wait_for()
        return page

    def change(self, script):
        """The form drawn anew from what the script makes of its notebook (`pages`)."""
        self.page.evaluate('(script) => { const pages = window.fake.tab().controls[0].NodeChildren; new Function("pages", script)(pages);'
                           ' window.fake.push(); }', script)
        self.page.wait_for_timeout(300)

    def order(self):
        return self.page.locator('wa-tab').evaluate_all('(tabs) => tabs.map((one) => one.textContent.trim())')

    def test_an_answer_of_the_server_leaves_the_typing_on_a_page_alone(self):
        page = self.open()
        page.locator('oes-field[data-control="611"] wa-input').click()
        page.keyboard.type('12')
        self.change("pages[1].State.Title = 'Goods (1)'")
        self.assertEqual(self.order(), ['Main', 'Goods (1)', 'Notes'])
        self.assertEqual(page.evaluate("document.activeElement?.closest('oes-field')?.dataset.control"), '611')
        page.keyboard.type('3')
        self.assertEqual(page.locator('oes-field[data-control="611"] wa-input').evaluate('(one) => one.value'), '123')

    def test_a_page_shown_again_comes_back_to_its_place(self):
        self.open()
        self.change('pages[1].State.Visible = false')
        self.assertEqual(self.order(), ['Main', 'Notes'])
        self.change('pages[1].State.Visible = true')
        self.assertEqual(self.order(), ['Main', 'Goods', 'Notes'])


if __name__ == '__main__':
    unittest.main()
