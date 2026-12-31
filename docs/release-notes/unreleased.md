# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

## Forms

- **`FullTextSearch`, the base's full-text search.** A string attribute of a catalog, a document or a chart
  (and of their tabular sections) has the *Full-text search* property; a catalog's and a chart's Description and
  Code have it too (over MCP: `metadata_get` / `metadata_set` `FullTextSearch` on the field's own id). With the base's mode on (`SetFullTextSearchMode(FullTextSearchMode.Enable)`, the *Data
  administration* right), every write puts its record's words into the index in the write's own transaction and a
  delete drops them - no queue, nothing to run after a write. `UpdateIndex(portion)` builds what a write cannot: the
  records written before a flag or the mode was switched on, or since `ClearIndex()`; `IndexTrue()` says whether
  anything is left, `UpdateDate()` when the build last completed. A call with two arguments - `UpdateIndex(merge,
  portion)` - is refused and says why. `CreateList(text, portionSize)` searches: plain words, each found as the
  beginning of an indexed word or within one letter in five of one, ranked; the list's parts hold only records the
  person may read, and `TotalCount()` counts after that filter. A list names where and how loosely it searches
  before `FirstPart()`: `SearchArea` is an array of catalogs, documents and charts (empty - every indexed one), and
  `FuzzyThreshold` the share of a word's letters that may differ, 0 to 50 percent (20 by default); `For Each` walks
  the part shown, and `List[i]` is `List.Get(i)`. With the mouse: *Administration - Full-text search
  index* and *Tools - Find in data* (the thin client; the browser client says they are not there yet). Tables:
  `sys_search_word`, `sys_search_entry`, `sys_search_state`.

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
