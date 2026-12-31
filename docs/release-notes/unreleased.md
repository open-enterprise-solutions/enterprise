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
- **A walk through two references of several types finds a field any of them has.** `Batch.Basis.Opened`, both references
  to any document, was refused with "none of the types 'Basis' may hold has it" when the first document that has a `Basis`
  allows no document with `Opened` there, though another does.
- **A reference reached through a reference of several types comes back whichever kind it is.** `Batch.Basis` was read by the
  type of the first document's `Basis`: when that one is narrower than another's, the other's values came back empty in the
  table a query is unloaded to, rows and totals alike, and a report lost its headings without a word.
- **A platform built on a Mac finds a text in a set of texts again.** With the C++ library of the current macOS SDK a set looked its texts
  up in another order than it kept them in and missed some: a query that reads ten fields or more through a join was refused with
  "Column unknown".
