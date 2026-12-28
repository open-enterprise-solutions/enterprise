"""The output - the pane at the window's bottom, folded under its tab until something is said; the status line under it."""
import unittest

from playwright.sync_api import expect

from harness import PageTest, tab

POST, CLEAR = 900, 901
# A message's level (ibMessage::ibLevel).
INFORMATION, ERROR = 1, 3
MENU = {'NodeChildren': [{'Title': 'Say', 'NodeChildren': [{'Title': 'Post', 'Command': POST},
                                                         {'Title': 'Wipe', 'Command': CLEAR}]}]}
SAID = {str(POST): {'Messages': {'NodeChildren': [{'Text': 'Posted', 'Level': INFORMATION}, {'Text': 'No stock', 'Level': ERROR}]}},
        str(CLEAR): {'Clear': True}}


class Output(PageTest):
    def show(self, **scenario):
        page = self.start({'tabs': [{**tab(), 'commands': [POST, CLEAR]}], 'menu': MENU, 'said': SAID, **scenario})
        self.pane, self.tab = page.locator('.output-page'), page.locator('.output .tab')
        return page

    def test_it_is_a_tab_at_the_bottom_until_it_is_opened(self):
        self.show()
        expect(self.pane).to_be_hidden()
        expect(self.tab).to_have_text('Messages')
        self.tab.click()
        expect(self.pane).to_be_visible()
        expect(self.tab).to_have_attribute('aria-selected', 'true')
        self.tab.click()
        expect(self.pane).to_be_hidden()

    def test_a_message_opens_it_and_the_focus_stays(self):
        page = self.show()
        self.menu_item('Say', 'Post').click()
        expect(page.locator('.output .message')).to_have_text(['Posted', 'No stock'])
        expect(self.pane).to_be_visible()
        self.assertEqual(page.locator('.output .message.error').text_content(), 'No stock')
        self.assertFalse(page.evaluate("document.querySelector('.output').contains(document.activeElement)"))

    def test_cleared_by_the_server_it_stays_open(self):
        page = self.show()
        self.menu_item('Say', 'Post').click()
        expect(page.locator('.output .message')).to_have_count(2)
        self.menu_item('Say', 'Wipe').click()
        expect(page.locator('.output .message')).to_have_count(0)
        expect(self.pane).to_be_visible()

    def test_its_menu_copies_and_clears(self):
        page = self.show()
        self.menu_item('Say', 'Post').click()
        lines = page.locator('.output .lines')
        lines.click(button='right')
        menu = page.locator('.popup-menu button')
        expect(menu).to_have_text(['Copy', 'Select all', 'Clear'])
        expect(menu.nth(0)).to_be_disabled()   # nothing is selected yet
        menu.nth(1).click()
        page.wait_for_function("String(getSelection()).includes('No stock')")
        lines.click(button='right')
        menu.nth(2).click()
        expect(page.locator('.output .message')).to_have_count(0)

    def test_its_sash_makes_it_taller(self):
        page = self.show()
        self.tab.click()
        before = self.pane.bounding_box()['height']
        sash = page.locator('.output .sash').bounding_box()
        page.mouse.move(sash['x'] + 50, sash['y'] + 3)
        page.mouse.down()
        page.mouse.move(sash['x'] + 50, sash['y'] - 57)
        page.mouse.up()
        self.assertAlmostEqual(self.pane.bounding_box()['height'], before + 60, delta=1)


class StatusLine(PageTest):
    def test_who_is_logged_in_is_said_beside_the_menu(self):
        page = self.start({'tabs': [tab()], 'users': ['Olena']}, wait=False)
        page.locator('form.login wa-button').click()
        expect(page.locator('header .user')).to_have_text('Olena')

    def test_nobody_is_said_where_the_base_has_no_users(self):
        page = self.start({'tabs': [tab()]})
        expect(page.locator('header .user')).to_be_hidden()

    def test_an_assistant_is_said_while_it_can_connect(self):
        page = self.start({'tabs': [tab()], 'schemas': {'7': {'Running': False}},
                           'menu': {'NodeChildren': [{'Title': 'Tools', 'NodeChildren': [
                               {'Title': 'Options', 'Schema': 7}, {'Title': 'Assistant window', 'Schema': 17, 'Command': 1}]}]}})
        lamp = page.locator('.assistant-status')
        off = lambda: self.menu_entry('Tools', 'Assistant window').evaluate("(one) => one.hasAttribute('disabled')")
        expect(lamp).to_be_hidden()
        self.assertTrue(off(), 'its window stands on the access running')
        self.menu_item('Tools', 'Options').click()
        page.locator('wa-dialog.assistant wa-checkbox').click()
        page.locator('wa-dialog.assistant .run wa-button').click()
        expect(lamp).to_contain_text('/pub/mcp/key')
        self.assertFalse(off())
        page.locator('wa-dialog.assistant .run wa-button').click()
        expect(lamp).to_be_hidden()


if __name__ == '__main__':
    unittest.main()
