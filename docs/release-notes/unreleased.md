# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

- **A form narrows its list.** `Documents.SetFilter("Status", Status)` keeps the dynamic list to the rows whose field
  compares as asked (`ComparisonKind`, Equal when not given) for as long as the form is open; `ResetFilter("Status")` takes
  it away. The condition is the form's: not saved, not in the list's settings, and the person's own filter is narrowed by
  it rather than replaced. The same field and comparison again replaces the value, so a period is two calls. A field the
  list does not have is refused with the ones it has. A switch over a list, a period picked in a dialog, a choice form
  opened for one owner could not be built over a list with no query of its own.

## Forms

## The browser client

## Metadata

## Fixes

- **A walk through two references of several types finds a field any of them has.** `Batch.Basis.Opened`, both references
  to any document, was refused with "none of the types 'Basis' may hold has it" when the first document that has a `Basis`
  allows no document with `Opened` there, though another does.
- **A reference reached through a reference of several types comes back whichever kind it is.** `Batch.Basis` was read by the
  type of the first document's `Basis`: when that one is narrower than another's, the other's values came back empty in the
  table a query is unloaded to, rows and totals alike, and a report lost its headings without a word.
- **A platform built on a Mac finds a text in a set of texts again.** With the C++ library of the current macOS SDK a set looked its texts
  up in another order than it kept them in and missed some: a query that reads ten fields or more through a join was refused with
  "Column unknown".
