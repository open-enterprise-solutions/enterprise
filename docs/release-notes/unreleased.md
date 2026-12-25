# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

- **A template cell says how its value is written.** A cell filled from a parameter or a template has a *Format*
  in the sheet's editor, in the language of `Format()`: `NFD=2` writes 8.33333 as 8.33, `DF=dd.MM.yyyy` a date
  without its time. The area put or joined writes every value of the cell with it, so a report no longer formats each
  value before it fills the area. A script reads and sets it as `SpreadsheetArea.Format`, an agent through
  `sheet_cell`. A text cell is written as typed.

## Script language

## Forms

## The browser client

## Metadata

## Fixes
