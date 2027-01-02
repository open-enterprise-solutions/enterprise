"""A field's simple choice, dropped under it: a date's calendar and a number's calculator (question SimpleChoice)."""
import unittest

from playwright.sync_api import expect

from harness import PageTest, tab

SIMPLE_CHOICE = 12
DATE, NUMBER = '1001', '1002'


class SimpleChoice(PageTest):
    def ask(self, type_id, value, locale='en_US', number_locale='en_US'):
        page = self.start({'tabs': [tab()], 'locale': locale, 'numberLocale': number_locale,
                           'request': {'Id': 50, 'Kind': SIMPLE_CHOICE, 'Value': {'t': type_id, 'v': value}}})
        page.locator('.simple-choice').wait_for()
        return page

    def answered(self):
        self.page.wait_for_function("window.fake.calls.some((call) => call.method === 'respond')")
        [answer] = self.page.evaluate(
            "window.fake.calls.filter((call) => call.method === 'respond').map((call) => call.params.Response)")
        return answer['Value']['v']

    def day(self, number):
        return self.page.locator('.calendar .day').get_by_text(str(number), exact=True)

    def test_a_day_pressed_and_ok(self):
        page = self.ask(DATE, '2026-12-28 01:00:54')
        self.assertEqual(page.locator('.calendar .day[aria-pressed="true"]').all_text_contents(), ['28'])
        self.day(5).click()
        page.locator('.calendar button').click()
        self.assertEqual(self.answered(), '2026-12-05 01:00:54')

    def test_a_double_press_takes_the_day(self):
        self.ask(DATE, '2026-12-28 00:00:00')
        self.day(7).dblclick()
        self.assertEqual(self.answered(), '2026-12-07 00:00:00')

    def test_the_keys_go_between_days_and_months(self):
        page = self.ask(DATE, '2027-01-31 08:30:00')
        page.keyboard.press('PageDown')
        expect(page.locator('.calendar .day[aria-pressed="true"]')).to_have_text('28')
        for key in ('ArrowRight', 'ArrowDown'):
            page.keyboard.press(key)
        page.keyboard.press('Enter')
        self.assertEqual(self.answered(), '2027-03-08 08:30:00')

    def test_the_month_and_the_year_are_chosen(self):
        page = self.ask(DATE, '2028-02-29 00:00:00')
        page.locator('.calendar input[type=number]').fill('2027')
        page.locator('.calendar select').select_option(index=11)
        page.locator('.calendar button').click()
        self.assertEqual(self.answered(), '2027-12-28 00:00:00')

    def test_the_week_begins_as_the_language_has_it(self):
        for locale, first in (('uk_UA', 'пн'), ('en_US', 'Sun')):
            page = self.ask(DATE, '2026-12-28 00:00:00', locale)
            self.assertEqual(page.locator('.calendar .week-day').first.text_content(), first)
            self.context.close()

    def test_a_figure_is_worked_out(self):
        page = self.ask(NUMBER, 12)
        for key in '+3':
            page.keyboard.press(key)
        page.keyboard.press('Enter')
        page.locator('.calculator .display', has_text='15').wait_for()
        page.keyboard.press('Enter')
        self.assertEqual(self.answered(), 15)

    def test_the_point_is_the_base_s_and_not_the_person_s(self):
        page = self.ask(NUMBER, 12.5, number_locale='uk_UA')
        expect(page.locator('.calculator .display')).to_have_text('12,5')
        for key in '+0.25':
            page.keyboard.press(key)
        expect(page.locator('.calculator .display')).to_have_text('0,25')
        page.keyboard.press('Enter')
        expect(page.locator('.calculator .display')).to_have_text('12,75')
        page.keyboard.press('Enter')
        self.assertEqual(self.answered(), 12.75)


if __name__ == '__main__':
    unittest.main()
