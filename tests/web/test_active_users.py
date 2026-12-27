"""The window Active users: who works in the base and the locks they hold, read again while it is up."""
import unittest

from harness import PageTest, tab

ACTIVE_USERS = 2
MENU = {'NodeChildren': [{'Title': 'Administration', 'NodeChildren': [{'Title': 'Active users', 'Schema': ACTIVE_USERS}]}]}


def session(user, session_id, **extra):
    return {'User': user, 'Program': 'Application Workspace', 'Type': 'Client', 'Started': '27.12.2026 21:00:00',
            'Computer': 'OFFICE', 'Session': session_id, 'Activity': '', **extra}


ANSWER = {'Sessions': {'NodeChildren': [session('Olena', 'a'), session('Petro', 'b', Activity='Posting')]},
          'Locks': {'NodeChildren': [{'Namespace': 'Catalog.Goods', 'Key': '7', 'Mode': 'Exclusive', 'User': 'Petro',
                                      'Acquired': '2026-12-27T21:05:00', 'Lock': 'c'}]}}


class ActiveUsers(PageTest):
    def show(self, answer=None, **scenario):
        page = self.start({'tabs': [tab()], 'menu': MENU,
                           'schemas': {str(ACTIVE_USERS): answer if answer is not None else ANSWER}, **scenario})
        page.locator('.menu wa-button', has_text='Administration').click()
        page.locator('wa-dropdown-item', has_text='Active users').click()
        page.wait_for_selector('wa-dialog.active-users[open] .tabulator-row')
        return page

    def answers(self, page, answer):
        """What the server answers from now on."""
        page.evaluate('([schema, answer]) => { window.fakeScenario.schemas[schema] = answer; }', [str(ACTIVE_USERS), answer])

    def test_who_works_in_the_base(self):
        self.show()
        self.assertEqual(self.rows_text('.active-users wa-tab-panel[name=users]'), [
            'Olena|Application Workspace|Client|27.12.2026 21:00:00|OFFICE',
            'Petro|Application Workspace|Client|27.12.2026 21:00:00|OFFICE|Posting'])

    def test_the_locks_are_under_the_second_tab(self):
        page = self.show()
        page.locator('.active-users wa-tab', has_text='Locks').click()
        page.locator('.active-users wa-tab-panel[name=locks] .tabulator-row').first.wait_for(state='visible')
        self.assertEqual(self.rows_text('.active-users wa-tab-panel[name=locks]'), ['Catalog.Goods|7|Exclusive|Petro|2026-12-27T21:05:00'])

    def test_somebody_who_came_in_is_shown(self):
        page = self.show()
        self.answers(page, {**ANSWER, 'Sessions': {'NodeChildren': [*ANSWER['Sessions']['NodeChildren'], session('Ivan', 'd')]}})
        page.locator('.active-users .tabulator-row', has_text='Ivan').wait_for()

    def test_the_cursor_stays_on_its_person(self):
        # …whoever goes from the rows above: the rows are read anew every second.
        page = self.show()
        page.locator('.active-users wa-tab-panel[name=users] .tabulator-row', has_text='Petro').click()
        self.answers(page, {**ANSWER, 'Sessions': {'NodeChildren': [ANSWER['Sessions']['NodeChildren'][1]]}})
        page.locator('.active-users .tabulator-row', has_text='Olena').wait_for(state='detached')
        self.assertIn('Petro', page.locator('.active-users wa-tab-panel[name=users] .current-row').text_content())

    def test_closed_it_asks_no_more(self):
        page = self.show()
        page.keyboard.press('Escape')
        page.wait_for_selector('wa-dialog.active-users', state='detached')
        self.answers(page, None)
        asked = "window.fake.calls.filter((call) => call.method === 'schema').length"
        before = page.evaluate(asked)
        page.wait_for_timeout(1500)
        self.assertEqual(page.evaluate(asked), before)


if __name__ == '__main__':
    unittest.main()
