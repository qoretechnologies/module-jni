# SpreadsheetDataProvider: in-memory spreadsheets for sandboxed callers

`qlib/SpreadsheetDataProvider` reads and writes `.xlsx`, `.xls` and `.ods` workbooks that are given and returned as
data, for callers that a sandbox restricts (qore#8486).  User documentation: the module's own pages
(`spreadsheetdataprovidersandbox`, `spreadsheetdataprovider_limits`).

## Components

| Part | File |
|------|------|
| Providers, factories, types, app and actions | `qlib/SpreadsheetDataProvider/*.qc`, `SpreadsheetDataProvider.qm` |
| The capability and the plain-data check (not exported) | `qlib/SpreadsheetDataProvider/SpreadsheetBridge.qc` |
| Reader and writer (public Java API of the module) | `src/java/org/qore/dataprovider/spreadsheet/SpreadsheetReader.java`, `SpreadsheetWriter.java` |
| Format readers | `XlsxSource.java` (POI package API + StAX), `XlsSource.java` (POI HSSF), `OdsSource.java` (JDK StAX) |
| Format writers | `XlsxSink.java` (POI SXSSF), `XlsSink.java` (POI HSSF), `OdsSink.java` (JDK StAX + ZIP) |
| Limits, zip-bomb guard, bounded output | `SpreadsheetLimits.java`, `InMemoryZip.java`, `BoundedOutputStream.java` |
| Temporary-file refusal and error mapping | `Poi.java` |
| Test fixtures (tests only) | `SpreadsheetTestHelper.java` |
| Tests | `test/SpreadsheetDataProvider.qtest`, `test/data-provider-external-io.qtest` |

The jar is `qore-dataprovider-spreadsheet.jar`; Apache POI and its dependencies are loaded from
`../ExcelDataProvider/jar/`, as the Word and Visio modules do, so the module adds no third-party jar.

## Why a capability

Java classes are `QDOM_UNCONTROLLED_API`; a sandbox that refuses uncontrolled APIs (the default) refuses them to the
code it governs, also when library module code calls them for that code.  The module therefore makes every Java call
in `SpreadsheetBridge::run()`, which its initialization registers with `SandboxManager::createSystemPolicyCall()`.
Rules that keep the capability narrow:

- it runs only fixed operations (open a reader on data, list worksheets, read a batch of records, open a writer, add
  a worksheet, write rows, finish, close), in code of the module's own Program;
- the Java reader or writer it is given must be an instance of the module's Java classes, which only an earlier call
  of the capability creates and which sandboxed code cannot reach (the classes are imported into the module's Program
  and not exported);
- every argument is checked to be plain data (`SpreadsheetBridge::checkData()`: strings, numbers, booleans, dates,
  binary, and lists and hashes of them) before the capability runs, so no object or callback of a caller runs inside
  it; anything else fails closed with `SPREADSHEET-OPTION-ERROR`;
- the capability is held in a `private:internal` static member of a final, non-exported class.

The app declares no `external_io`: it does no I/O, so the catalog offers it to sandboxed callers.

## Pending: callers with `PO_NO_UNCONTROLLED_APIS`

With a sandbox and `PO_NO_UNCONTROLLED_APIS` on the caller, a Java variant resolved at run time inside the capability
is refused on the caller's parse options, while one resolved at parse time is not (qore#8495).  With qore#7832 step 1,
a caller restricted from the file system or the network is refused Java classes in the same way.  Both need the
declared capability-domain relief of qore#8624; `SpreadsheetBridge::init()` is the one place that creates the
capability and will declare it.  Until then the test of such callers is skipped with a reason that names qore#8624.
The relief covers only the capability's own code: the test that a restricted caller is still refused the generic Java
classes (`Jni::java::io::File`, `Jni::java::lang::Runtime`, the module's own Java classes) runs today and guards it.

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
- archives: at most 10000 entries, and an entry that has expanded to more than 100 KiB must not expand more than 100
  times (POI's `ZipSecureFile` default, which the Excel module's workbooks are opened with);
- `max_rows`: data rows per worksheet; on reading, raised by the batch that would return the first row past the
  limit, so a search that stops earlier is not refused;
- columns: 16384 per row (fixed), and the format limits on writing (`.xls`: 65536 rows, 256 columns).

The options may be set up to their ceilings, which default to the option defaults; `SpreadsheetLimitCeilings::set()`
raises them up to the hard maximums (256 MiB, 1 GiB, 1048576 rows) and is refused to sandboxed code
(`SandboxManager::checkProcessWideRegistration()`) and to code restricted from process control.  A refusal is also
logged with `AbstractDataProvider::logCaughtError()` (provider class, operation and limit name only), so that a host
can raise an alert for it; there is no alert hook in the data provider API.
