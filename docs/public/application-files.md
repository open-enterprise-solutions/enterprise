# Application files

An application can be kept in a source repository apart from its database: metadata, modules, forms, report
compositions, spreadsheet layouts and binary assets. No records, user accounts or passwords. Keep the database
itself outside version control.

## Saving and loading

- **Studio:** *Application → Save application to files…* / *Load application from files…*. The directory
  is on the studio's own computer; the files travel to the server and back as one packet.
- **MCP:** `app_export_files` / `app_import_files` — the directory is on the server's host.

```json
{"name":"app_export_files","arguments":{"directory":"/path/to/repository/application"}}
{"name":"app_import_files","arguments":{"directory":"/path/to/repository/application","confirm":true}}
```

Loading replaces the edited application; it does not save or apply the database. Check it, save it and review
the database differences before applying (`app_check`, `database_diff`, `app_save`, `app_apply`).

## Several people on one application

*Group development* - a pane on the right of the studio, opened from the menu *Application* - keeps the application in a git
repository. Each person works in a base of their own; the repository is where their work meets.

- **Nothing is connected** - the pane says what it is for and offers two ways in: *Shared folder…*, one everybody sees, so people on
  one network need no host; or *Repository's address…* - GitHub, GitLab, any git host. An empty one takes your application as the first;
  the application of one that has it is read in place of the edited one, asked first. What is put and what is taken is saved in the
  base with it; what the base runs stays as it is until it is updated.
- **My changes** - the parts the edited application differs in from what you put last (`Catalog.Goods`); a double click shows the
  difference of the text. Say below what you have done and press *Put into the repository*: it is written down under your name and is
  there for everybody at once.
- **The others' changes** - what they have put and you have not taken: when, who, and their words.
  *Take them* reads it into the edited application and saves it. What the base runs is not touched: check it, and update the base.
- **Nothing is captured.** Changes of different parts meet by themselves. The others were first - you are asked whether to take theirs
  and put yours after them. Both changed one place - the parts are named, and you are asked whose stays there.
- **The bar above** - *Refresh* reads your changes again and asks the repository for the others'; each title says what time it is true of; *History* says who put what;
  *New branch…*; *Disconnect*.

### Two people, from the first day

1. **The first connects.** *Application → Group development → Shared folder…*, and a folder both see - `\\files\shop`, empty. It becomes
   the repository, and the edited application is in it at once.
2. **The second joins.** A new empty base of their own, its studio, and the same folder: the application is read in place of the empty
   one. *Update database* - and both have the same application, each over data of their own.
3. **A day's work.** Edit. *My changes* lists the parts; write what you have done, *Put into the repository*.
4. **The others' work.** *Refresh*, *Take them*. What they changed is in the edited application now: look at it, update the database.
5. **Something large, apart.** *New branch…* takes the changes with it and leaves the common branch as it is.

| What is said | What to do |
|---|---|
| *Put your own changes first: … of them are not in the repository* | put them, then take the others' or the other branch |
| *'Goods' and 'Customers' have one number…* - and nothing has been taken | whoever has not put theirs yet takes the others' and makes it anew |
| *The application edited in this base is another one than the repository's* | the base is new, or another application was loaded into it: *Disconnect*, and connect this one to a repository of its own |
| *There is no Git on this computer* | install Git, and connect again |

**Disconnect** removes the working copy and what has not been put into the repository from it; the repository and the application stay as
they are. The pane is for whoever may administer the application.

### Where it is kept

Git runs on the developer's computer, where the studio is, and has to be installed there; the server hands the edited application over and
takes it back. The working copy is in the folder of a base that lies on this computer, `repository`; for a base on an application server -
in the person's own folder for the program. It is an ordinary one: any Git program opens it. The application lies in its `application`
directory - the layout below; what else the repository holds is left alone.

Access is the person's own: their key, a login their Git keeps, or the window it asks them in. A put bears the name their Git knows, and
where it knows none - their name in the base. A shared folder belongs on the disk to whoever connected first; the studio tells Git to
read it all the same, and the others need nothing set.

**Two parts of one number are refused.** Each base numbers its own parts, so two people who each add one give both the
same number. The get names the two; whoever has not sent theirs yet makes it again after taking the other's.

## Layout

```
application.json                  the application itself
Catalog/Goods/node.json             a part: its type's folder, its name's under it
Catalog/Goods/Attribute/Price/…     its parts, in folders under it
SharedModule/Main/Module.txt        a text of several lines, beside its node
Document/Receipt/ObjectModule.Module.txt   …at any depth of a value: the names on the way, a dot between
SharedTemplate/Logo/Template.bin    a binary, beside its node
```

- A node file is the node in the engine's JSON form: `NodeType` (by name when the name reads back as the same
  type, else by number), `NodeId`, the fields in their order, `NodeRaw` for a transitional raw block.
- A field kept in a file is `{"NodeFile": "Module.txt"}`; a node's children are `NodeFolders`, the list of their
  folders in order - a file of its own, `NodeFolders.txt`, a folder a line: two people who each added a part have each added a line,
  and both stay.
- A part is two folders: its type (as the registry names it — `Catalog`, `SharedModule`), then its `Name`; a part
  with no name by its GUID, or by its place (`item-N`).
- A file beside a node is named by its field — inside a sub-node or a list, by the names on the way
  (`ObjectModule.Module.txt`, `Forms.0.txt`); where a name cannot be a file name, or is repeated, by the places
  on the way (`field-N`, `field-N.M`).
- Names are compared without case: two parts that differ only by case refuse, rather than becoming one folder on
  Windows or macOS.
- The metadata ids stay in the content (`NodeId`): references use them, and loading keeps them.
- UTF-8 throughout. Saving an unchanged application again gives the same paths and bytes.
- A date is its ISO text (milliseconds when there are any), read back as a date by whoever expects one.

## Publication and refusal

- Choose a directory of its own **inside** the repository — not the repository root, not the database directory.
  A directory that holds anything but an earlier export (a `.git`, a stray file) is refused, and left alone.
- The new export is written into a sibling staging directory, the old one moved aside, the new one renamed into
  place; a failure puts the old one back. A crash between the renames can leave the old export at
  `.stage-<GUID>.previous` — rename it back. Do not save to one directory from two places at once.
- Removed parts disappear from the directory on the next save.
- Loading reads every file the export names before anything changes, and refuses: an unknown format version, a
  missing file, a name given twice, a path out of the directory, a symbolic link, too deep a nesting, a type not
  known to this build. A refused load leaves the edited application as it was.
