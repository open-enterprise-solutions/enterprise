# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

## Forms

## The browser client

## Metadata

## Fixes

- **A number series goes on from its greatest number**, not from the code that sorts last. Records loaded with
  codes of another width (`A-000067` beside `A-0000068`) sent the series back to a number already taken, and a
  document with unique numbers was refused on every write; codes of a longer prefix no longer count either.
