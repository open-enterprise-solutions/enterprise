# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

## Forms

## The browser client

## Metadata

## Fixes

- **Two controls are equal only when they are one control.** `=` between controls compared their kind, so any two
  pages were equal, and so were any two tables: `Pages.ActivePage() = Controls.First` was true on every page, and a
  module choosing a branch by the page shown always took the first. A control is now equal to itself alone.
