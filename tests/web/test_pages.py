"""A notebook's pages: what the person is doing on one outlives the server's answers, and the pages keep their order."""
import unittest

from harness import PageTest, column, table


def page_of(control_id, title, *controls, **state):
    return {'NodeType': 'Page', 'ControlId': control_id, 'Orient': 8, 'State': {'Title': title, **state},
            'NodeChildren': list(controls)}


def field(control_id, caption):
    return {'NodeType': 'Field', 'ControlId': control_id, 'HorizontalStretch': 0, 'VerticalStretch': 0,
            'State': {'Caption': caption, 'Text': ''}}


class Pages(PageTest):
    def open(self, scenario=None, **state):
        pages = {'NodeType': 'Pages', 'ControlId': 900, 'State': {'ActivePage': 901, 'Version': 1, 'Stretch': 12, **state}, 'NodeChildren': [
            page_of(901, 'Main', field(611, 'Number')), page_of(902, 'Goods'), page_of(903, 'Notes')]}
        page = self.start({'tabs': [{'title': 'Document', 'controls': [pages], 'table': table()}], **(scenario or {})})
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

    def active(self):
        return self.page.evaluate("document.querySelector('oes-pages wa-tab-group').active")

    def pending(self):
        """The pages picked that the calls carried, held till then."""
        return self.page.evaluate("""window.fake.calls.flatMap((call) => call.params?.Pending ?? [])
            .filter((event) => event.Event === 10).map((event) => event.Args.Page)""")

    def test_a_page_picked_waits_for_the_next_call(self):
        # Nothing on the server runs on it: a call for each page turned held the window till the answer.
        page = self.open()
        page.locator('wa-tab[panel="902"]').click()
        page.locator('wa-tab[panel="903"]').click()
        page.wait_for_timeout(200)
        self.assertEqual(self.sent(10), [])
        self.assertEqual(self.pending(), [])
        self.change("pages[0].State.Title = 'First'")
        self.assertEqual(self.pending(), [903], 'the last one, once')
        self.assertEqual(self.active(), '903')

    def test_a_page_somebody_listens_for_is_told_at_once(self):
        page = self.open(Subscribed=[10])
        page.locator('wa-tab[panel="902"]').click()
        page.wait_for_timeout(200)
        self.assertEqual([event['Args']['Page'] for event in self.sent(10)], [902])
        self.assertEqual(self.active(), '902')

    def test_a_page_the_server_shows_goes_over_the_one_picked(self):
        # The frame before named the same page: only its Version says that it was chosen again.
        page = self.open({'showsPage': 901})
        page.locator('wa-tab[panel="902"]').click()
        page.wait_for_timeout(200)
        self.assertEqual(self.active(), '902')
        self.change("pages[0].State.Title = 'First'")
        self.assertEqual(self.active(), '901')

    def test_a_page_shown_again_comes_back_to_its_place(self):
        self.open()
        self.change('pages[1].State.Visible = false')
        self.assertEqual(self.order(), ['Main', 'Notes'])
        self.change('pages[1].State.Visible = true')
        self.assertEqual(self.order(), ['Main', 'Goods', 'Notes'])

    def test_what_a_height_caps_scrolls_inside_it(self):
        # Kept to its natural height, a page was drawn over what stands below it; a table's own floor stood over the cap (#915).
        pages = {'NodeType': 'Pages', 'ControlId': 900, 'MaximumSize': '-1,150', 'State': {'ActivePage': 901},
                 'NodeChildren': [page_of(901, 'Main', *[field(610 + n, f'Field {n}') for n in range(8)])]}
        page = self.start({'tabs': [{'title': 'Document', 'controls': [pages, field(700, 'Under')],
                                     'table': table(node={'MaximumSize': '-1,120'})}]})
        page.locator('oes-field[data-control="700"] wa-input').wait_for()
        page.wait_for_timeout(200)
        box = '(one) => { const at = one.getBoundingClientRect(); return [at.top, at.bottom, at.height]; }'
        _, bottom, height = page.locator('oes-pages').evaluate(box)
        self.assertAlmostEqual(height, 150, delta=1)
        self.assertGreaterEqual(page.locator('oes-field[data-control="700"]').evaluate(box)[0], bottom)
        body = page.locator('oes-pages wa-tab-group').evaluate("""(group) => { const body = group.shadowRoot.querySelector('[part~=body]');
            return [body.clientHeight, body.scrollHeight]; }""")
        self.assertGreater(body[1], body[0], 'the page scrolls under its tabs')
        self.assertAlmostEqual(page.locator('oes-table').evaluate(box)[2], 120, delta=1)

    def test_a_table_on_a_page_takes_the_height_the_page_has(self):
        # The pages took the height the form gave them and handed none of it on: the table stood at its least height, the
        # rest of the page empty under it.
        goods = {'NodeType': 'Table', 'ControlId': 500, 'NodeChildren': [column(501, 'Name')],
                 'State': {'Visible': True, 'Stretch': 12, 'ViewMode': 2, 'Version': 1,
                           'Rows': {'Begin': True, 'End': True, 'Before': 0, 'Count': 105, 'NodeChildren': []}}}
        pages = {'NodeType': 'Pages', 'ControlId': 900, 'State': {'ActivePage': 901, 'Stretch': 12}, 'NodeChildren': [
            page_of(901, 'Goods', field(611, 'Number'), goods), page_of(902, 'Notes', field(621, 'Note'))]}
        page = self.start({'tabs': [{'title': 'Document', 'controls': [pages], 'table': table(node={'MaximumSize': '-1,60'})}]})
        page.locator('oes-table[data-control="500"]').wait_for()
        page.wait_for_timeout(200)
        box = '(one) => { const at = one.getBoundingClientRect(); return [at.top, at.bottom, at.height]; }'
        _, bottom, height = page.locator('oes-pages').evaluate(box)
        self.assertGreater(height, 400, 'the pages have the form')
        # …down to the panel's own padding (26px) and the form's gap
        self.assertAlmostEqual(page.locator('oes-table[data-control="500"]').evaluate(box)[1], bottom, delta=35)
        # …and the page behind its tab has the same place
        page.locator('wa-tab[panel="902"]').click()
        page.wait_for_selector('oes-field[data-control="621"] wa-input', state='visible')
        self.assertAlmostEqual(page.locator('oes-pages').evaluate(box)[2], height, delta=1)


if __name__ == '__main__':
    unittest.main()
