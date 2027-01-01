# Access rights

**What.** What a user may do in a base is said in two parts, both on the application's **roles**: the
**rights** - may this user read, write, delete objects of this kind at all - and the **row restriction** -
which of their rows. A user is given roles; a session carries them from login to logout.

**Why.** A right checked only where an object is opened is skipped by every road that does not open one: a
query, a report, a list. So both parts are enforced at the one door every read and write goes through,
and choosing another road does not avoid them. A row restriction is a script handler on the role, not an
SQL template woven into queries: when a user does not see a row, the debugger can stop in the handler and
show why.

## Rights

- **On an object kind:** `Read`, `Write`, `Delete` on catalogs, documents, charts and registers; `Use` on
  commands, forms, sections and predefined jobs.
- **On the application:** `Administration`, `DataAdministration`, `UpdateDatabase`,
  `ActiveUsers`, `SingleUserMode`, `ModeAllFunctions`, `ExternalConnection` - a call from outside with
  no person at it: an HTTP service's, or an assistant's signed in at the base's own address
  ([web-addresses.md](web-addresses.md#an-assistant-from-outside)), which needs `Assistant` too - and
  `Assistant` / `DataAssistant` - the two an assistant over MCP needs. These three are off until granted.
- **Full access.** An application that declares no roles is not governed by them; a user with
  `Administration` has every right.
- **The right comes first.** A query names its tables; each is asked for its right before any row is
  read, and the first refusal ends the query. A refusal is an error naming what was refused, never an
  empty result - unless the query says `SELECT ALLOWED`, which asks for exactly "what I may see": a
  refusal then reads as no rows.
- **Nested queries and `UNION` branches read under the same rights.** A query inside another, the source
  of every composed report, and each branch of a `UNION` is asked for its right and filtered by the roles.
  With `ALLOWED`, a branch the user may not read is empty and the others are read; said once, `ALLOWED`
  covers every query nested in the one that says it, `IN (SELECT …)` included. A closed table an outer join
  fills is empty too, and the rows it is joined to stay; joined any other way, it empties the answer. A journal of documents
  reads its documents this way and has a `Read` right of its own.
- **An object's lines are the object's.** `Document.Order.Goods` is read under the `Read` right of the document and its row
  restriction: a line of a document the reader may not see is not read, whether or not the query names the document. A
  handler is asked about the document alone, never about its sections.
- **A register's readings are the register's.** `Balance`, `Turnovers`, `BalanceAndTurnovers`, a slice, an
  accounting register's totals, a calculation register's base and its recalculation marks, a sequence's borders: each is read under its register's `Read` right
  and its register's row restriction. The restriction stands inside the reading, before anything is summed: a balance
  by item leaves out the warehouses the role keeps out, though the query names no warehouse. One that names a figure of
  the reading (`QuantityBalance > 0`) is laid over the finished rows, kept apart by every dimension. A calculation
  register's base adds up only the base records its reader may read; `GetBase` in a script adds up every one.
- **A read made for a user is that user's.** A list's next page, a report composed over MCP - read on a
  connection of their own - carry the rights and restrictions of the user they are read for.
- **What a privileged module reads is its own.** A reference it has read is read again, under the rights of
  whoever asks it for a field next; a source it hands out (`Data.Catalogs.Goods`) is read under the rights of
  whoever runs it. A value it returns is a value: what it must not say, it does not return.
- **A command is asked for `Use` as it runs**, whichever road leads to it - a section, a button, an address -
  and a section does not list what may not be opened.

## Row restrictions

A role may have `OnAccessRead` and `OnAccessWrite`. The engine calls them on every query, once for each
table it reads, with the source, the operation (`Read`, `Create`, `Write`, `Delete`) and a verdict to set.
The handler narrows the source and grants:

```
Procedure OnAccessRead(Source, Operation, Allowed)
{
    if (Source.Type == Type("DocumentRef.Invoice")) {
        Source = restrict s in Source where s.Organisation == SessionParameters.Organisation;
    }
    Allowed = True;
}
```

`restrict` is the short form and the one to write. `Source = Source.Where(Function(x) { … })` is the same
restriction spelled long — for a condition that comes in as a function.

The handler tells sources apart by `Source.Type`: the type of one row of the source — a reference's
(`CatalogRef.X`, `DocumentRef.X`), a register's record key's (`AccumulationRegisterRecordKey.X`) - for
its readings too, whose rows are its own folded. `Source` itself is not compared: that raises, and the
query is denied.

A join is written with `restrict`: `Source = restrict s in Source join a in <table> on s.Warehouse =
a.Warehouse where …;`. What it compares against comes from **session parameters**, filled once by the
session module and refused to every later write, so the restricted code cannot widen its own filter. A join
takes one key; where either of two fields will do - a transfer's two warehouses - the allowed ones stand in a
list: `where s.WarehouseFrom in (own) || s.WarehouseTo in (own)`, `own` an array. Over
MCP, `role_restrict` composes a handler from its clauses and answers what the compiler made of it.

## What it guarantees

- **No road around it.** Text queries, LINQ, reports, dynamic lists and object reads and writes all pass
  the same door; code that must read unfiltered (the engine's own totals, say) says so where it reads.
- **A mistake closes, never opens.** A role with no handler imposes nothing. A handler that throws, falls
  through or leaves `Allowed` unset denies.
- **A write is checked as one statement.** A create is a guarded `INSERT … SELECT`, a rewrite a guarded
  `UPDATE`, a delete a guarded `DELETE`; an object row that the filter keeps the statement off is refused.
  A register's set is addressed by its recorder and may be empty, so for it nothing written is no verdict.
- **A rewrite is checked on both sides.** The row must pass the restriction as it was, and as it is
  written: one the rewrite would take out of the role's reach is read back through the restriction,
  not found, and refused, and the transaction takes the rewrite back. The read back is one more query,
  by the row's key, and only where a restriction applies.
- **Several roles compose by their mode.** A permitting role (`CompositionMode = Union`, the default) adds:
  one admitting a row or a right is enough. A restricting role (`Intersection`) grants nothing and
  subtracts: its restriction holds whatever the others admit, and an explicit `True` in it means "no
  objection", not a grant. So an organisation separator is declared once, not repeated in every role, and
  the verdict does not depend on the order roles were given.
- **Live, not cached.** A handler runs on every query and reads the constants and settings of the moment;
  only which handlers a user has is resolved once per session.
- **The same filter on reads and writes.** A condition through references (`x.Contract.Organisation`) and a
  `restrict … join` become a correlated `EXISTS`: a filter that does not multiply rows.

## Where it stops

- One handler serves every table: a condition on a field one source has throws on the others, and the
  role then denies. Branch on `Source`. A register's reading carries fewer fields than the register - no
  recorder or line, a balance no period: a condition on a field it does not carry denies the reading.
- `restrict … where` sees only the source; a joined table is filtered by its own `.Where` inside the join.
- On Firebird, a join over a computed table or several sources is read through an inner join: it filters
  reads only and can repeat a row.
- A condition on a left-joined table, folded into the query's `WHERE`, turns that join into an inner one.
