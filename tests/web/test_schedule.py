"""A schedule edited: its lists of days and months ticked in the table every window has, its sentence as it is made."""
import unittest

from playwright.sync_api import expect

from harness import PageTest, tab

SCHEDULE = 16


class Schedule(PageTest):
    def show(self, **schedule):
        return self.start({'tabs': [tab()], 'request': {'Id': 50, 'Kind': SCHEDULE, 'Schedule': {'IntervalSeconds': 3600, **schedule}}})

    def turn_to(self, page_title):
        self.page.locator('.job-schedule wa-tab', has_text=page_title).click()

    def tick(self, text):
        self.page.locator('.job-schedule wa-tab-panel[active] .tabulator-row', has=self.page.get_by_text(text, exact=True)).first.locator('input').click()

    def answered(self):
        self.page.locator('wa-dialog[open] wa-button', has_text='OK').click()
        self.page.wait_for_function("window.fake.calls.some((call) => call.method === 'respond')")
        return self.page.evaluate("window.fake.calls.find((call) => call.method === 'respond').params.Response.Schedule")

    def test_the_days_ticked_are_its_mask_and_its_sentence(self):
        page = self.show(DaysOfWeek=1)
        self.turn_to('Weekly')
        monday = page.locator('.job-schedule wa-tab-panel[active] .tabulator-row', has_text='Monday').locator('input')
        expect(monday).to_be_checked()
        self.tick('Wednesday')
        expect(page.locator('.job-schedule-sentence')).to_contain_text('Wed')
        self.assertEqual(self.answered()['DaysOfWeek'], 0b101)

    def test_days_of_the_month_and_months_are_lists_of_their_own(self):
        self.show()
        self.turn_to('Monthly')
        self.tick('5')
        self.tick('last day')
        self.tick('March')
        answered = self.answered()
        self.assertEqual((answered['DaysOfMonth'], answered['DaysOfMonthFromEnd'], answered['Months']), (1 << 4, 1, 1 << 2))


if __name__ == '__main__':
    unittest.main()
