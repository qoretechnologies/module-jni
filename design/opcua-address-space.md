# OPC UA address spaces without a client (OpcUaAddressSpace)

`OpcUaAddressSpace` checks and normalizes address-space documents and converts them from and to NodeSet2 XML. It is a
module of its own so that sandboxed code can use it (qore#10252).

## Why a module of its own

Every call of a Java class is an uncontrolled API, and a sandbox refuses it to the code that it governs, also when
library code makes the call. For `OpcUaDataProvider` the refusal is right: its classpath has a network client. The
parser only transforms data that it is given.

A library module that declares `UNCONTROLLED_API` is relieved of a caller's restriction for all of its code
(qore#8523), so the declaration must not be made by a module that can reach a client. The relief applies to modules in
the directories of the process-wide module path, not to modules loaded by path.

| Component | Content |
| --- | --- |
| `org.qore.opcua.addressspace` (Java) | parser, NodeSet2 reader and writer, limits; uses only the JDK and `org.qore.jni.Hash` |
| `qore-dataprovider-opcua-address-space.jar` | the package above, and nothing else |
| `OpcUaAddressSpace.qm` | the public operations, their capabilities, the checks of arguments and results |
| `OpcUaDataProvider` | its public functions call `OpcUaAddressSpace`; its own Java classes use the same jar |

Both modules add the jar with `global-add-relative-classpath`, so one class loader, which all Programs share, defines
the package. A class loader looks a class up in its parent first: if one module added the jar to its own class loader
and the other one to the shared one, the classes already loaded and those loaded later would come from different class
loaders, and Java refuses access between them to what is not public. A restricted caller can be the first one to load
`OpcUaAddressSpace`, as the directives of a library module are not refused because of the parse options or the sandbox
of the code that loads it. Restricted code does not reach the package by name: it cannot import a Java class, whatever
class loader has it, nor add to the shared class loader; a jar of its own cannot replace a class of the package, as the
shared class loader is asked first.

## The operations

`describe()`, `importNodeSet2()` and `exportNodeSet2()` each call one private function through a capability
(`SandboxManager::createSystemPolicyCall()`), created when the class is initialized. A capability is not governed by the
caller's sandbox, so its safety rests on what the functions do:

- each function calls one fixed Java method; no class, method, file name or URL comes from the caller
- arguments are plain data: an object or a call reference is refused before Java runs, so no code of a caller runs in
  an operation
- results and errors are plain data: the Java exception stays in the module, and errors are raised outside of the
  handler so that they do not chain it
- no file, network or process I/O is made. The XML parsers refuse document type declarations, and neither follow
  schema locations nor process inclusions

`CapabilityDomains` is `DOM_EXTERNAL_PROCESS` only. A new operation has to keep all of these rules.

## Limits

The limits of a sandbox do not cover memory that Java uses, so the module has its own (`DefaultLimits`, at most
`MaxLimits`). They apply to every caller, and only trusted code can change them, as they apply to the process.

| Limit | What is counted |
| --- | --- |
| `max_text` | characters of a document or of XML, and text that is repeated while it is resolved (aliases, namespace URIs, browse paths) |
| `max_nodes` | endpoints, XML nodes, and the containing nodes that an export adds |
| `max_elements` | values of a document, XML elements, and the numbers of their `ArrayDimensions` |
| `max_depth` | nested values and XML elements, and segments of a browse path |

A document is checked in Qore before it is copied to Java. XML is read once by a streaming parser that checks the
limits before the document tree is built. What can be larger than the document that causes it is counted before it is
made: escaped text, lists from an attribute and the segments of a path.

An operation runs outside of the caller's sandbox, so neither its time nor the size of its result counts there; only
the limits of the module bound them.

## Tests

- `test/OpcUaAddressSpace.qtest`: the operations, each limit, each order of loading the two modules, XML that names
  files and addresses, callers with a sandbox and with parse options, what sandboxed code can reach, and
  copies of the module with planted code
- `test/test-opcua-address-space-jar.py`: the classes in the jar, the classes that they refer to, and the forms of the
  XML parser calls (only from a reader, never from an address)
- `test/OpcUaDataProvider.qtest`: the public functions of the provider
