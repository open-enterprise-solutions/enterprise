# Where it already lives

The most common reason a change is redone: the engine already did it, somewhere the author had no way to guess, and a
second way was built beside the first. This is the list of the places people went past. Look here before you write
something new, and point your assistant at it.

It is a list of doors, not of everything. When what you need is not here, ask **what the studio does when a person does
it by hand**, and follow that; the questions to go through are in [development.md § 3](development.md). Paths are from
`src/engine/`.

## How things look and change

| You need to | It is done by |
|---|---|
| Colour, align or restyle a cell by its value | The conditional appearance: `ibConditionalAppearanceDescription`, `core/description/compositionDescription.h`. A column keeps only what is one for all its cells |
| Lay one font over another, or give a size to one that has none | `ibFont::Over`, `core/graphics/font.h` |
| Tell a view that what it shows has changed | The notifier of the object shown: `ibSpreadsheetNotifier` (`core/spreadsheet/spreadsheetObject.h`), `ibDataViewModelNotifier` (`core/tabular/tabularModelView.h`). Not a counter beside it, and not a refresh by the caller |
| Show rows in the browser — a list, a hierarchy, a tree, a window's own | `RowsTable` (`webserver/www/src/table/rowsTable.js`) gives them to the page's one table (`table.js`): the cursor, the keys, a cell's field with its buttons are there. Never a table or a tree of your own — `tests/web/test_one_table.py` refuses it |
| Change several rows of the browser's table - read on, let go of, read anew | `RowDrawing.once` (`webserver/www/src/table/rowDrawing.js`): the rows drawn stay as they are when others come and go around them, else drawn once after all of it, the window on the row it stood on; which rows stand drawn under a scroll is its `cover` |
| Change the order of children | `ChangeChildPosition` on the server (`backend/metaCollection/metaObject.h`); `orderChildren` in the browser (`webserver/www/src/controls/control.js`) |
| Stand something beside an object's form - its files, prices, a report on it | `Leading` on the attribute that refers to the object; each object says its own: `GetLeadingAttributeArrayObject`, `backend/metaCollection/metaObjectComposite.h`. The page is opened by `ibFormVisualDocument::ShowPage` |
| Read a text written in several languages | `ibBackendLocalization::GetTranslateGetRawLocText(raw)`, `backend/backend_localization.h`: the session's language, no language to pass |

## Properties and metadata

| You need to | It is done by |
|---|---|
| Write a property from a script, the inspector or MCP | `ibPropertyGate::SetValue` / `SetDataValue`, `backend/propertyManager/propertyObject.h`; over MCP `ibMcpSetProperty`, `frmserver/mcp/mcpTool.h` |
| Ask what a field says: its link, its format, what may be chosen | The source that holds the field, by the field's id: `GetTypeLink`, `GetFormat`, `GetSelectMode`, `AdjustValue` of `ibSourceDataObject`, `backend/srcDataObject.h`. Not the metadata behind it |
| Copy an object, give it new ids and bind its forms again | `CopyMetaObject` / `PasteMetaObject`, `backend/metaData.h`; a property that holds ids has the pair `CopyNodeValue` / `PasteNodeValue` |
| Ask whether a type holds a reference, an enumeration, a primitive | `ContainKind(ibClassKind_Reference)` of the type, `core/description/typeDescription.h`, beside `ContainType`: no loop of your own over its classes. Of one class its id answers, `IsReference(clsid)`, `core/clsid.h` |
| Refuse a name an object may not take | The object itself: `OnRenameMetaObject`, `backend/metaCollection/metaObject.h` - a field refuses the name of another field of its owner. Not `ibMetaData` |
| Find a type by its name | `GetAvailableCtor(name)` of the application, `backend/metaData.h`; it asks the common registry behind its own |
| Read a type an assistant names, by its name, its id or a whole description | `ibMcpReadTypeDescription`, `frmserver/mcp/mcpTool.h`: it refuses an unknown one. `ibTypeDescriptionMemory::ReadNode` keeps an unknown id, since an application is read through it |
| Refuse a change of the structure | The table's `m_beforeChange`, attached in `ContributeTables` by the metaobject that declares the table. Not the comparison of the two structures |

## Data

| You need to | It is done by |
|---|---|
| Fold, sort or filter what is in the base | The query door, `ibDataQueryBuilder`, `backend/query/dataQueryBuilder.h`. Not a value table filled first |
| Know which values a list, a table or an array stands for in a comparison | The value: `ibValue::GetListValues`, `backend/compiler/value.h` - what `in` reads, in the code and in a query |
| Know whether a source's rows are references | Its provider: `ResolveReferenceType(source)`, `backend/query/queryProvider.h`; 0 - nothing refers to it, and a row is a record |
| Sort, find or total rows already held | `SortRows`, `IndexOf`, `TotalOf` of `ibValueModelStorage`, `backend/tabularModel.h`: one for the value table and the tabular section |
| Ask which field a column of a query stands for | `ibDeclaredColumn(source, column)`, `backend/query/queryable.h`, through every nested query. The maker of the column says it: `ibTempColumn::StandsFor`, as it says its picture, its availability and its role in a balance |
| Walk an expression of a query | `ibQueryForEachOperand`, `ibQueryForEachChild`, `core/query/queryAST.h` |
| Read a guid from text | `ibGuid::parse`, `core/guid.h`; it says when the text is not one |

## Sessions, jobs, programs

| You need to | It is done by |
|---|---|
| Have the base to yourself for a while | `ibSingleUserScope`, `backend/session/session.h` |
| Run something in the background | `RunBackground` from a script; `ibJobManager::StartBackground` with an `ibBackgroundRequest` from the engine, `backend/job/jobManager.h` |
| Show a sheet that is composed still | `ibSpreadsheetObject::SetComposing`, `core/spreadsheet/spreadsheetObject.h`: the sheet holds the work, whoever shows it draws the wheel (`IsComposing`), and the finished one is moved into it; what ended with none says why (`SetComposeError`), and it is seen where the wheel was |
| Get a form, the one open already or a new one | `CreateAndBuildForm`, `backend/metaCollection/metaFormObject.h`: it looks for the open one by its key itself |
| Take an argument of a script's call that may be left out | `CastValue<Class>(paParams, lSizeArray, index)`, `backend/value_cast.h`: null when it was |
| Bind a table or a sheet of a form to its attribute anew | `RefreshModel()` of the control, `frmserver/visualView/ctrl/` |
| Let a form hear what happens to its object | `ibBackendValueForm::ExecAsEvent`, `backend/backend_form.h`; what a module is offered comes from its owner's `GetStandartProcedures` |
| Start a program with a password | `ibStartProcess` with `ibLaunchSecrets`, `core/launchTicket.h`: over the child's input, never its command line |
| Find a program that stands beside this one | `ibExecutablePath(name)`, `core/fileSystem.h` |
| Stop in order when told to: a signal, a console closing, the cluster | `ibCrashGuard::InstallStopSignals`, `IsStopRequested`, and `MarkStopped` once it is done, `core/diagnostics/crashGuard.h` |
| Open a base by its kind, or add a kind | `ibDatabaseDriver::Get(kind)`, `DATABASE_DRIVER_REGISTER` beside the layer, `backend/databaseLayer/databaseDriver.h` |
| Speak to a cluster, or teach it a verb | `ibClusterConnection`, `core/server/clusterConnection.h`; the words and what they carry are `ibClusterControl`'s, `core/server/clusterControl.h` |
| Hold the threads of a connection | `ibIoThreads`, `core/net/ioThreads.h`, by reference; Asio's own names stay in `core/net` |
| Add an option to a client's command line | `ibAppClient::OnInitCmdLine`, `frmclient/app.h`: the studio and the workspace share it |

---

**Keep it true.** A door found missing here in a review is added in the same commit, and a door that is renamed or
moved is changed here with it. All the names above were checked against the code on 2026-12-22, those
added since on the day they were added.
