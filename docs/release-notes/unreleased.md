# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

## Forms

## The browser client

## Metadata

## Fixes

- **A number is written with its language's decimal separator.** A field, a table column, a report and `Format()`
  wrote every number with a point, `500.00`, in a Ukrainian or Russian session too, unless the format named `L` or
  `NDS`. A number is now written with the decimal separator of the language spoken, `500,00`, as its dates already were
  in that language, and a number typed with it is read. `NDS` and `L` written still win; `String()` keeps the point, as
  its text is read back as a number.
