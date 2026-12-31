# Performance

**What.** Measured times of two bases, one of a payroll's size and one of a company's books: what a person waits for, what
several people working at once carry, and where it stops growing.

**Why.** Whether a base of your size will do is asked before an application is built. The figures say it for a known base on
a known machine, and the script side of them can be repeated on yours.

## What was measured

- **The base.** 40 000 employees in 50 departments, 160 000 rates as of a date, and over 4 million movements in the four kinds of
  register: two accumulation registers, an information register, an accounting register in correspondence and a calculation
  register. A Firebird file base of 4.3 GB, 5.7 GB by the end.
- **The machine.** A laptop: Intel Core i7-11800H (8 cores), 32 GB, an NVMe disk, Windows 11. Clients, server and database are on
  it together, so no network is in the figures.
- **The builds.** Release x64 is what is shipped. Debug x86, with every check a debug build makes, is what speed is accepted in
  ([development.md](../development.md), § 6). Both ran the same program over the same base, on 2026-12-23.
- **The road.** The one a user's work takes: documents posted by their handlers, queries through the query language, reports
  composed into a spreadsheet, the client over its protocol.

## One person working

| What is asked | Release x64 | Debug x86 |
|---|---:|---:|
| open a list of 40 000 rows | 7 ms | 49 ms |
| its next 40 rows | 2 ms | 11 ms |
| search in it | 1 ms | 12 ms |
| open a document of 800 lines | 24 ms | 137 ms |
| open the list of 750 000 ledger entries | 14 ms | 98 ms |
| the list of 1.7 million accruals grouped by employee, a page of its 40 000 groups | 8 ms | not measured |
| one employee's rate as of a date | 6 ms | 19 ms |
| what is owed to one employee | 7 ms | 22 ms |
| what is owed to a department of 800 | 61 ms | 103 ms |
| the rates of a department, joined to its people | 0.29 s | 0.31 s |
| what is owed to 40 000 people, by department | 0.35 s | 0.43 s |
| four registers joined for a department | 0.42 s | 0.97 s |
| the calculation base of a department of 800, one month's records | 0.2-0.4 s | not measured |
| ...of every month up to it, seven years in | 1.7 s | not measured |
| labor cost, 50 departments by 12 months, as a report | 24 ms | 134 ms |
| the trial balance of a year, as a report | 0.13 s | 0.19 s |
| a payroll sheet of 40 000 people, as a report | 3.3 s | 13.6 s |

The engine's own work is four to seven times faster in Release; what the database does is the same in both. The calculation base, the
grouped list and the rates filtered by a department's code were measured the same day on the same base, later, after what they
showed was mended.

### A script that computes

20 000 steps of a script with no base in them, asked of an HTTP service: the server's own time for one caller, and how many such
calls a second eight callers got.

| 20 000 steps of | Release, one | Debug, one | Release, eight at once | Debug, eight at once |
|---|---:|---:|---:|---:|
| calls of a function | 3 ms | 90 ms | 317 /s | 17 /s |
| building and searching strings | 9 ms | 178 ms | 227 /s | 18 /s |
| decimal arithmetic with rounding | 7 ms | 121 ms | 265 /s | 40 /s |
| reading and writing a `Map` | 6 ms | 117 ms | 254 /s | 10 /s |
| filtering and selecting over a collection | 4 ms | 67 ms | 296 /s | 51 /s |

### A report filtered by a field it does not show

The query selects generously - department, employee, amount - and the report shows two of them; the reader filters by the
third. Release x64; in every row the answer was the same as with the condition written into the query.

| The report | Filtered | The condition written in the query | Not filtered |
|---|---:|---:|---:|
| what is owed to people, a department | 0.28 s | 0.26 s | 2.7 s |
| balance and turnovers by month, one person | 6 ms | 24 ms | 8.0 s |
| departments with a `LEFT JOIN` to what they owe, one person | 5 ms | 5 ms | 6.1 s |
| two registers in a `UNION`, a department | 0.12 s | 0.12 s | 0.9 s |
| a nested query that folds, a department | 0.13 s | 0.13 s | 1.5 s |
| people with a `LEFT JOIN` to their rates, a department | not measured since | 0.35 s | 1.0 s |

An author does not write such conditions, and a field nobody reads costs nothing: select what a reader may want to filter by.

## People posting at once

A payroll of 800 people, posted: 4 800 movements into five registers, their totals kept in the same transaction.

| Posting at once | Release x64, people a second | …movements a second | Debug x86, people a second |
|---|---:|---:|---:|
| 1 | 641 | 3 850 | 181 |
| 4 | 1 173 | 7 040 | 437 |
| 8 | 1 380 | 8 280 | 480 |

A month of 40 000 employees is posted in half a minute by eight callers.

- **Totals stay equal to the movements**, whatever was posted at once: checked by adding up every movement after the runs.
- **Payments do not overdraw.** 120 payments of 20 000 asked by eight callers from people who were owed 130 000 each: six were
  paid to each, the rest refused, nobody went below zero ([record-locks.md](record-locks.md)).

## A hundred people at once

One web server, Release x64. Each person opens lists, scrolls, searches, opens and closes documents, an action every 3 seconds -
beside the postings every 1.5.

| People | Median action | 95 % within | The longest | The server |
|---|---:|---:|---:|---|
| 10 | 3 ms | 27 ms | 0.53 s | 321 MB |
| 50 | 3 ms | 25 ms | 82 ms | 418 MB |
| 100 | 3 ms | 25 ms | 59 ms | 576 MB, a fifth of one core |
| 100, beside two posting payrolls without a pause | 4 ms | 43 ms | 236 ms | 713 MB |

Nobody was refused. With no pause between their actions, eight clients take 528 calls a second.

## A company's books, everybody at once

A second base: an accounting application in which a year was lived, measured on the same laptop on 2026-12-31, Release x64. An
application cluster with one server holds it as a Firebird file; the people are programs that speak the client's protocol,
open a list, copy a document and post it, and wait for every answer. They ran on the laptop too.

People who pause for three seconds between their steps, as people do - 48 reading, 16 posting:

| What is waited for | Median | 95 % within |
|---|---:|---:|
| a list | 15-17 ms | 80-125 ms |
| a document opened | 17-18 ms | 38-45 ms |
| a report opened | 42-56 ms | 97-135 ms |
| a payment posted | 31-36 ms | 61-83 ms |
| a receipt of goods posted | 59-63 ms | 142-163 ms |
| a sale posted, its goods taken out of their lots | 74-87 ms | 152-180 ms |

And with no pause at all, which is what the server can do:

| At once | Posted a minute | Lists and documents opened a minute |
|---|---:|---:|
| 1 posts receipts, sales and payments in turn | 720 | |
| 8 | 2 668 | |
| 16 | 2 528-2 720 | |
| 16 post payments | 3 544-3 860 | |
| 16 post payments, 16 read | 1 725-1 836 | 3 900-3 990 |
| 16 post sales of different goods | 1 371-1 693 | |
| 16 post sales of the same two goods | 760 | |

- **Sixteen busy people take all eight cores.** More of them post no more, each waits longer.
- **A lot of goods is a queue.** A sale holds the lots it takes from until it is written, so that nobody sells them twice; the
  sales of the same goods go one after another, the others side by side. With readers taking the processor beside them the
  queue moves slower still: 16 posting receipts, sales and payments over the ten goods this base has post 684 documents a
  minute beside 16 readers, where without them they post 2 600.
- **A server's memory is its connections'**, some 30 MB each. `Connections = 16` in the base's `infobase.conf` instead of 32 served
  the 64 people above as fast with 746 MB instead of 1 036, and posted 15 % less with nobody pausing.
- **A ledger of 190 000 entries**: a year's trial balance with its dimensions in 18-43 ms, a month closed in 7.6 s on average.

## What keeps it fast

- **Ask a balance for what is needed.** A condition in the table's own parameters - `Balance(&At, Department = &D)` - reads the
  totals of that key; one through a reference, `Employee.Department = &D`, finds the employees first and then reads the same way.
- **A reader's filter goes to the table its field comes from** ([query-language.md](query-language.md)). Laid over a finished
  report it is read inside: a department's balances and turnovers by month in 0.2 s, where the same query with the filter
  held outside takes 7.
- **A list is grouped by a reference.** Its groups are read off the table the reference points into, a page at a time, in that table's
  order; the list's sort orders the records inside a group. A group with a figure of its own has to be folded, every record of it.
- **See what was done with a query.** *Debug → Performance measurement* shows under each query the *Platform plan* - which filter went
  into which table, which join was not made, what was read into memory - and under each statement the database's own.
- **The first dimension is not the only way in.** A register's records and totals are indexed by each of its dimensions, so a
  join or a condition by any of them is a lookup.
- **Ask a base for its month.** `BaseAccrual(&Month)` answers for every record registered up to the month; with
  `WHERE B.RegistrationPeriod = &Month` around it, for that month's alone, and that costs the same however long the history is.
- **Post in parts.** Several documents of some hundreds of lines, posted at once, use the machine; one document of everybody
  does not.
- **Totals split over several rows** (`SplitTotals`, on by default) let postings of the same period go on side by side
  ([registers.md](registers.md)).

## Where it stops

- **The last page of a grouped list** looks for records whose object is empty or gone, and for that reads the source whole: 2 s over
  1.7 million records. A grouping of a few values is one such page as it opens.
- **A file base is one machine's.** Programs of one base are all 32-bit or all 64-bit: Firebird refuses the second kind while the
  first has the base open. Many people work through a server ([application-cluster.md](application-cluster.md),
  [browser-client.md](browser-client.md)), not each by a program that opens the file over a network folder.
- **The system writes a file base to the disk, within seconds; Firebird does not flush it at each posting.** A program that
  crashes loses nothing; a power cut can lose the last postings and may damage the file. A copy is made once a week by the
  platform's own job ([jobs.md](jobs.md)). Where the power is not to be relied on, delete the two `MaxUnflushed…` lines of
  `_fb/firebird.conf`: every long posting is then flushed, and the postings are a third slower.
- PostgreSQL was not measured under this load.
