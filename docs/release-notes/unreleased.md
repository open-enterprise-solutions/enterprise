# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

## Forms

- **`FullTextSearch`, the base's full-text search.** `GetFullTextSearchMode()` and
  `SetFullTextSearchMode(FullTextSearchMode.Enable | Disable)` read and switch the mode, kept in the base
  and changed with the *Data administration* right; a base where nobody switched it on answers `Disable`.
  There is no index yet: `UpdateIndex(merge, portion)` and `ClearIndex()` succeed and do nothing,
  `IndexTrue()` is `False` and `UpdateDate()` the empty date, so a module that keeps an index fresh runs.

## The browser client

## Metadata

## Fixes
