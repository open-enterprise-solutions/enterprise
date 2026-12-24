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
