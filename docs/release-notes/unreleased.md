# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

## Forms

- **Forms tell each other that something happened.** `NotifyForms(name, parameter, source)` runs
  `NotificationProcessing(EventName, Parameter, Source)` in every form open in the session whose module has it, in the
  order the forms were opened, the sender's own included, before it returns: a list rereads its rows when a document
  form tells it the document was written. A failure in a handler goes to the sender, as an event's does, and the forms
  after it are not told. With no window - a background job, an HTTP service - nobody is told and nothing is refused.
  The designer offers `NotificationProcessing` among a form module's procedures (#921).

## The browser client

## Metadata

## Fixes

- **A form remembers what a person chose last time.** An attribute marked `RememberValue` keeps its value between opens: it is
  written when the form closes and is back, for the same person, before `BeforeOpen`. The module sees the values as one
  Structure in `OnSaveData(Data)` and `OnRestoreData(Data)`, and may keep its own keys there too (#824).
