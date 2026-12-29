# SpreadsheetDataProvider: in-memory spreadsheets for sandboxed callers

`qlib/SpreadsheetDataProvider` reads and writes `.xlsx`, `.xls` and `.ods` workbooks that are given and returned as
data, for callers that a sandbox restricts (qore#8486).  User documentation: the module's own pages
(`spreadsheetdataprovidersandbox`, `spreadsheetdataprovider_limits`).

## Components

| Part | File |
|------|------|
| Providers, factories, types, app and actions, option logic (declares only `PROCESS_CONTROL`) | `qlib/SpreadsheetDataProvider/*.qc`, `SpreadsheetDataProvider.qm` |
| The fixed Java operations (declares `UNCONTROLLED_API`) | `qlib/SpreadsheetJavaBridge/SpreadsheetJavaBridge.qm` |
| Operation dispatch of the providers (not exported) | `qlib/SpreadsheetDataProvider/SpreadsheetBridge.qc` |
| Reader and writer (public Java API of the module) | `src/java/org/qore/dataprovider/spreadsheet/SpreadsheetReader.java`, `SpreadsheetWriter.java` |
| Format readers | `XlsxSource.java` (POI package API + StAX), `XlsSource.java` (POI HSSF), `OdsSource.java` (JDK StAX) |
| Format writers | `XlsxSink.java` (POI SXSSF), `XlsSink.java` (POI HSSF), `OdsSink.java` (JDK StAX + ZIP) |
| Strict reader of one worksheet | `StrictSheetReader.java`, `StrictFormat.java` (number formats) |
| Formula text (shared formulas moved, ODF to A1) | `FormulaText.java` |
| Display format codes (shared with the Excel and ODS modules) | `src/java/org/qore/dataprovider/format/SpreadsheetFormatCode.java` |
| Limits, zip-bomb guard, bounded output | `SpreadsheetLimits.java`, `InMemoryZip.java`, `BoundedOutputStream.java` |
| Temporary-file refusal and error mapping | `Poi.java` |
| Test fixtures (tests only) | `SpreadsheetTestHelper.java` |
| Tests | `test/SpreadsheetDataProvider.qtest`, `test/SpreadsheetStrictSheetGrid.qtest`, `test/data-provider-external-io.qtest` |

The jar is `qore-dataprovider-spreadsheet.jar`; Apache POI and its dependencies are loaded from
`../ExcelDataProvider/jar/`, as the Word and Visio modules do, so the module adds no third-party jar.

## Why a separate bridge module with capabilities

Java classes are `QDOM_UNCONTROLLED_API`; a sandbox that refuses uncontrolled APIs (the default) refuses them to the
code it governs, also when library module code calls them for that code.  Every Java call is therefore made in a
system-policy capability (`SandboxManager::createSystemPolicyCall(call, CapabilityDomains)`), one per fixed
operation, which the `SpreadsheetJavaBridge` class creates in its static initializers, in one place (`capability()`),
so no registration function is public.  `CapabilityDomains` is `DOM_EXTERNAL_PROCESS` only: the restriction class of
a restricted or sandboxed caller that the runtime of the Java classes does not enforce (it enforces `FILESYSTEM`
and `NETWORK` through the sandbox policy); `test/SpreadsheetDataProvider.qtest` pins it and that `capability()`
passes it unchanged.  A caller restricted from uncontrolled APIs (`PO_NO_UNCONTROLLED_APIS`) is relieved
for the bridge module's own code because the module declares `UNCONTROLLED_API` in its header (the library-module
relief, qore#8523); the module code that a sandboxed caller loads first is still library code.

The relief of a library module that declares `UNCONTROLLED_API` (qore#8523) applies to every function of the module
for every caller, so the declaring module is minimal:

- it holds only the fixed operations (open a reader on data, list worksheets, open a worksheet, read a batch of
  records, read the raw grid, read a worksheet strictly, close; open a writer, add a worksheet, write rows, finish, close) and the ceilings of
  the limits; the providers, their options and the parity logic are in `SpreadsheetDataProvider`, which does not
  declare the domain;
- no operation is selected by a name from caller data: each public function calls its own capability; no class,
  method, file, path or URL is taken from a caller, and the options are plain values that tune the parse or the write;
- every argument is checked to be plain data (`checkData()`: strings, numbers, booleans, dates, binary, and lists and
  hashes of them) before a capability runs, so no object or callback of a caller runs inside it; the limits are
  checked again against the ceilings, which the bridge module holds and which only trusted code may change;
- nothing of the module's Program leaves an operation: the Java readers and writers stay in the bridge module and are
  named by random 128-bit handles, results are checked to be plain data, and every error is raised again as a
  `SPREADSHEET-*` error with a string description and plain-data `arg`, outside the handler, so the original error
  (which can hold a Java `Throwable`) is not chained;
- the operations start no thread, pool task or asynchronous I/O (none of the POI, commons-compress or JDK XML code
  used does).

### The no-I/O invariant

A system-policy capability is not governed by the sandbox of its caller: inside it, the bridge module's code could
reach files, the network and processes through the Java classes and the Qore builtins, which the sandbox refuses to
the caller directly.  The file-system and network policies of the caller's sandbox therefore protect nothing here;
the safety of the bridge rests on its operations alone: they are fixed, take plain data only, and do no file,
network or process I/O (temporary files are refused, XML parsing is hardened).  Every operation added to the bridge
must keep this invariant, and so must every library that its Java code calls.

The app declares no `external_io`: it does no I/O, so the catalog offers it to sandboxed callers (which holds only
while the invariant above holds; `test/data-provider-external-io.qtest` expects `"Spreadsheet": False`).

## Callers with `PO_NO_UNCONTROLLED_APIS`

A sandboxed caller with `PO_NO_UNCONTROLLED_APIS` can use the provider on a Qore library whose library-module relief
decides a module's own code by the running code's Program (qore#8634) and whose run-time variant checks follow it
(qore#8495).  The test of such a caller finds whether the Qore has them by their behaviour (a sandboxed round trip;
a refusal for the uncontrolled-API domain skips the test with a reason naming them, any other error fails it), so it
runs without change on a Qore that has them.  The relief covers only the bridge module's own code: the test that a
restricted caller is still refused the generic Java classes (`Jni::java::io::File`, `Jni::java::lang::Runtime`,
`load_class()` of any class, also after the relieved operations have run) runs on every Qore and guards it.

## Option parity with the ExcelDataProvider module

The read, write and profile options have the names and semantics of the ExcelDataProvider module's, for all three
formats (Qorus sheet and output contracts use them); `test/SpreadsheetDataProvider.qtest` checks the records against
the Excel provider's for the option sets that the contracts give, the display formats against the Excel and ODS
providers' writers, and the profiles against the Excel and ODS providers' profiles.  Adaptations:

- `worksheet` is a name only, also a name such as `0` or `2024`; a position is given with `worksheet_index` (the
  Excel provider also takes a 0-based position string in `worksheet`, which is ambiguous with such names);
- without `data_cells`, the data starts in the first column of the header cells (the Excel provider starts it in
  column `A`); without names, columns are named by their letters and the sample gives their number (the Excel
  provider names the fields of each row by cell reference);
- a cell of a shared `.xlsx` formula gets the first cell's formula text with its relative A1 references moved (the
  Excel provider renders it with POI's formula parser, which needs an XmlBeans workbook); `.ods` formulas are
  converted to A1 notation as the ODS provider converts them;
- `column_masks` uses the ValueMask conversion and `SpreadsheetFormatCode` of the Excel and ODS modules; `.ods` data
  styles are common styles in `styles.xml`, as the content is streamed;
- the profile reads data only (`path` is refused), an `.ods` error cell has no value as in the Excel profile, and the
  cells kept are bounded (10000000).

## Strict reading

`SpreadsheetProfileDataProvider::readStrictSheetGrid()` serves programs that process the values; the other readers
give what can be shown of a workbook.  `StrictSheetReader` is therefore a reader of its own over the same archive and
XML classes, and the tolerant readers have no strict mode:

- a cell has `value` only if it can be taken as it is, and otherwise `error`; what the file holds has other names
  (`text`, `cached_value`), so that a caller that reads only `value` never gets a doubtful one;
- a number is compared as a decimal with the double read from it (`isExact()`): whole numbers must be equal, any other
  number must be the double rounded to the digits of the text, at most 17;
- serials below 61 of the 1900 date system are errors, as programs differ in the day that they name;
- times with an elapsed-time format (`[h]:mm`) are the error `elapsed_time`: 1500 hours are the number 62.5, which
  would otherwise be a date in 1900.  `.ods` files name such a format only in the style, which is not read, so there
  only the length of the time counts;
- a date in an `.xlsx` file is a number, and only its format tells it.  `FormatCode` decides this from the format code,
  as POI's `DateUtil` takes a format that it does not know as one of numbers.  The formats 27 to 36 and 50 to 58, which
  East Asian versions of Excel use without a definition, are dates or times in each of these languages; a format that is
  neither clearly of dates nor of numbers is the error `unknown_format`.  A cell in an `.ods` file has a type;
- all parts are inflated once and counted before any is read (`InMemoryZip.getRawInputStream()`), so one limit bounds
  the whole workbook; repeats of `.ods` cells, `text:s` counts and further uses of shared strings are counted before
  they are built;
- rows before the header row are read for the array formulas that reach into later rows, and for nothing else; the
  range of such a formula is kept as one last row per column, so the time does not depend on the number of formulas;
- the Java class returns the values of each row as a list by column, and the cells are made of them in Qore, as a hash
  for each cell takes several times as long to pass to Qore;
- number formats are told only if the caller asks for them.  `StrictFormat` names a format only if it is known exactly
  (`plain`, or `zero_pad` for zeros and nothing else); everything else is `other` or `unknown`.  The style of an
  `.ods` cell is its own, or that of its row or its column, and its data style can be that of a parent in
  `styles.xml`.  Each of them can name a style of `styles.xml` directly.  A data style that `content.xml` does not
  have is looked for in the common styles and then in the automatic ones of `styles.xml`: the default header of
  LibreOffice has a date with the format of two decimal places, and its cells with this format then name that one.
  Programs differ in the order of the row and the column; the row comes first here.  An attribute of a number that is
  not known gives `unknown`;
- hidden rows and columns and merged ranges are reported by position, and are for the caller to judge;
- the headings, the layout and the chosen columns of a wide worksheet are read by the same class (`Mode`), so they
  have the same limits for the file, the same choice of the worksheet and the same refusals. The layout checks the
  cells as the others do, but keeps none; repeated `.ods` rows are counted and not visited. Hidden rows and columns
  are bits by position, and only the first 1,000 merged ranges by position are kept, so that many entries in a small
  file need neither time nor memory; if others had to be dropped, `more_merged` is true. The content of a column that
  is not chosen is not checked, but the same pass records if there is any after the header row (`other_columns`), so
  that data without a heading is not lost unseen; it is told by the same rule as for a chosen column, where an empty
  string is content only if a formula gives it;
- errors name positions, limits and the worksheet asked for, and never the content of a cell; messages of the parsers
  are replaced for this reason.

## No I/O in the Java code

- input is a `byte[]`; `.xlsx` and `.ods` archives are read through `InMemoryZip` (commons-compress `ZipFile` over a
  `SeekableInMemoryByteChannel`), which inflates an entry only when it is read;
- POI's temporary files are refused for the duration of every operation with POI's thread-local
  `TempFileCreationStrategy` (`Poi.call()`), so an operation that would create one fails with
  `SPREADSHEET-TEMP-FILE-ERROR` instead of writing a file; other users of POI are not affected;
- `.xlsx` output uses SXSSF with an in-memory `StreamingSheetWriter` subclass whose worksheet XML is kept deflated in
  memory, and `SXSSFWorkbook.writeAvoidingTempFiles()`;
- XML parts are read with the JDK's StAX parser with DTDs and external entities disabled (`Xml`): the `.xlsx`
  workbook, worksheets and styles (cell date formats are read from `styles.xml` with it, not with POI's XmlBeans
  `StylesTable`), and the `.ods` `content.xml`; POI's own parsers read the `.xlsx` content types, relationships, package
  properties and shared strings with POI's `XMLHelper` defaults, which refuse a document type declaration;
- relationships to external targets (external workbook links, linked OLE objects, hyperlinks) are never followed, and
  embedded objects (`xl/embeddings`, `.xls` OLE storages) are never read; `.xls` external references are only records,
  and formula cells give their cached values;
- no class is loaded by a name from the data, and no reflection is used: the module imports three fixed Java classes;
- `test/SpreadsheetDataProvider.qtest` checks each of these with crafted workbooks that refer to a local marker file
  and to a listening local socket: no marker is returned and no connection is made.

## Memory-safety limits

Every limit raises `SPREADSHEET-LIMIT-ERROR` before the memory is used:

- `max_size`: the input size, checked first, and every output buffer (`BoundedOutputStream`); `.xls` output counts
  the size of each value as it is added, as HSSF holds the workbook in memory;
- `max_uncompressed_size`: each inflated archive entry, and four times the value for all entries read by a reader;
- archives: at most 10000 entries, checked by `InMemoryZip` for `.xlsx` and `.ods` alike.  How many times an entry
  expands is not limited, as LibreOffice's `.ods` files with uniform data expand more than 100 times; the sizes are
  limited.  POI's own `ZipSecureFile` limits would pre-empt them for `.xlsx` with a format
  error: its maximum file count (1000) is raised to the module's limit for the POI classes of the module's class
  loader (`XlsxSource.allowArchiveEntries()`, only ever raised), and its entry size, text size and inflate ratio
  limits apply only to POI's own zip readers, which the module does not use (it gives POI an `InMemoryZip`);
- `max_rows`: data rows per worksheet; on reading, raised by the batch that would return the first row past the
  limit, so a search that stops earlier is not refused;
- columns: 16384 per row (fixed), and the format limits on writing (`.xls`: 65536 rows, 256 columns).

The options may be set up to their ceilings, which default to the option defaults; `SpreadsheetLimitCeilings::set()`
raises them up to the hard maximums (256 MiB, 1 GiB, 1048576 rows) and is refused to sandboxed code
(`SandboxManager::checkProcessWideRegistration()`) and to code restricted from process control.  A refusal is also
logged with `AbstractDataProvider::logCaughtError()` (provider class, operation and limit name only), so that a host
can raise an alert for it; there is no alert hook in the data provider API.
