# -*- mode: qore; indent-tabs-mode: nil -*-

/*  write-provider-release.ql Copyright 2026 Qore Technologies, s.r.o.

    Shared checks of the write data providers that write a file or stream when they are finished: a provider that is
    released without commit() or finishCreate() leaves its output as it was (qore#10273)
*/

%include LentClientCloseTest.qc

#! Checks what a write data provider does with its output when it is released, committed or finished
class WriteProviderReleaseChecks {
    public {
        # the text of the file that is there before
        const Before = "the file that was there before";
    }

    private {
        # the test that makes the assertions
        Test t;

        # the directory for the files
        string dir;

        # returns a provider of the class to test for an option hash
        code make;

        # returns a provider of a class derived from it for an option hash
        code make_derived;

        # a record to write
        hash<auto> rec;

        # True if the provider writes no data without a record
        bool empty_without_records;

        # True if the provider takes only one record
        bool one_record;

        # a location handler is registered once for the process
        static ReleaseTestHandler handler = WriteProviderReleaseChecks::getHandler();
    }

    constructor(Test t, string dir, code make, code make_derived, hash<auto> rec, bool empty_without_records = False,
            bool one_record = False) {
        self.t = t;
        self.dir = dir;
        self.make = make;
        self.make_derived = make_derived;
        self.rec = rec;
        self.empty_without_records = empty_without_records;
        self.one_record = one_record;
    }

    private static ReleaseTestHandler getHandler() {
        ReleaseTestHandler rv();
        FileLocationHandler::registerHandler("release-test", rv);
        return rv;
    }

    # makes the file that is there before, or replaces the file with it
    static writeBefore(string path) {
        File f();
        f.open2(path, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(Before);
    }

    check() {
        foreach hash<auto> i in ({"provider": make, "derived provider": make_derived}.pairIterator()) {
            checkPath(i.key, i.value);
            checkStream(i.key, i.value);
            checkData(i.key, i.value);
            checkPipeline(i.key, i.value);
            checkFailure(i.key, i.value);
            checkReentry(i.key, i.value);
            checkCreator(i.key, i.value);
            checkCopies(i.key, i.value);
        }
        checkLost("provider", make, True);
        # a derived class can have written the records itself
        checkLost("derived provider", make_derived, False);
    }

    # records that were created, but not written, leave the output as it was, and the release tells that they are lost
    private checkLost(string label, code make, bool raises) {
        string path = dir + "/release-output";
        on_exit {
            unlink(path);
        }
        BinaryOutputStream os();
        foreach hash<auto> opts in ({"path": path}, {"stream": os}, {}) {
            string l = sprintf("%s with %s", label, opts.firstKey() ?? "data");
            writeBefore(path);
            *hash<ExceptionInfo> ex = getError(sub () {
                AbstractDataProvider prov = make(opts);
                prov.createRecord(rec);
                if (!one_record) {
                    prov.createRecord(rec);
                }
                delete prov;
            });
            if (raises && opts) {
                t.assertRegex("^[A-Z]+-WRITE-ERROR$", ex.err, l);
                t.assertRegex(one_record ? "^1 record .* lost" : "^2 records .* are lost", ex.desc, l);
            } else {
                t.assertNothing(ex, l);
            }

            # given up
            t.assertNothing(getError(sub () {
                AbstractDataProvider prov = make(opts);
                prov.createRecord(rec);
                prov.rollback();
                prov.rollback();
                t.assertThrows("CREATE-RECORD-ERROR", \prov.createRecord(), rec);
                prov.commit();
                delete prov;
            }), l + ": rollback()");

            # returned
            t.assertNothing(getError(sub () {
                AbstractDataProvider prov = make(opts);
                prov.createRecord(rec);
                t.assertGt(0, call_object_method(prov, "getData").size());
                delete prov;
            }), l + ": getData()");

            # an error that ends the load reaches the caller alone
            ex = getError(sub () {
                AbstractDataProvider prov = make(opts);
                prov.createRecord(rec);
                throw "TEST-ERROR", "the load failed";
            });
            t.assertEq("TEST-ERROR", ex.err, l + ": an error ends the load");
            t.assertNothing(ex.next, l + ": an error ends the load");

            # an exception that was active before does not hide that records are lost
            try {
                throw "EARLIER-ERROR";
            } catch () {
                ex = getError(sub () {
                    AbstractDataProvider prov = make(opts);
                    prov.createRecord(rec);
                    delete prov;
                });
                t.assertEq(raises && opts, exists ex, l + " in a catch block");
            }

            # an exception that is active at the creation does not hide that records are lost, unless one is raised later;
            # it counts only in its thread, and only until it has been handled
            {
                AbstractDataProvider prov;
                Queue same();
                Queue other();
                Queue result();
                *hash<ExceptionInfo> lost;
                try {
                    on_error {
                        prov = make(opts);
                        other.push(make(opts));
                        lost = getError(sub () {
                            AbstractDataProvider prov0 = make(opts);
                            prov0.createRecord(rec);
                            delete prov0;
                        });
                    }
                    throw "EARLIER-ERROR";
                } catch (hash<ExceptionInfo> ex0) {
                    t.assertEq("EARLIER-ERROR", ex0.err, l);
                }
                t.assertEq(raises && opts, exists lost, l + " created and released while an exception is active");
                prov.createRecord(rec);
                same.push(remove prov);
                ex = getReleaseError(same);
                t.assertEq("TEST-ERROR", ex.err, l + " created while an exception is active");
                t.assertNothing(ex.next, l + " created while an exception is active");
                background sub () {
                    result.push(getReleaseError(other, True));
                }();
                ex = result.get(1m);
                t.assertEq("TEST-ERROR", ex.err, l + " released in another thread");
                t.assertNothing(ex.next, l + " released in another thread");
            }

            t.assertEq(binary(Before), File::readBinaryFile(path), l + ": the file is unchanged");
            t.assertEq(0, os.getData().size(), l + ": the stream gets nothing");
        }
    }

    # releases the provider while an exception ends its scope
    private *hash<ExceptionInfo> getReleaseError(Queue q, bool create = False) {
        return getError(sub () {
            AbstractDataProvider prov = q.get();
            if (create) {
                prov.createRecord(rec);
            }
            throw "TEST-ERROR";
        });
    }

    private *hash<ExceptionInfo> getError(code c) {
        try {
            c();
        } catch (hash<ExceptionInfo> ex) {
            return ex;
        }
    }

    # an error of the output is raised by the call, and the release adds no other error
    private checkFailure(string label, code make) {
        ReleaseTestOutputStream os(True);
        int calls;
        *hash<ExceptionInfo> again;
        *hash<ExceptionInfo> ex = getError(sub () {
            AbstractDataProvider prov = make({"stream": os});
            prov.createRecord(rec);
            on_error {
                calls = os.calls;
                # nothing is written later: the error is raised again
                again = getError(\prov.commit());
            }
            prov.commit();
        });
        t.assertTrue(exists ex, label);
        # Apache POI raises an error of its own, without the reason
        t.assertRegex("no space for the test|Failed to save", ex.desc, label);
        t.assertGt(0, calls, label);
        t.assertEq(calls, os.calls, label + ": nothing is written later");
        t.assertEq(ex.err + ": " + ex.desc, again.err + ": " + again.desc, label + ": the same error again");
        t.assertNothing(ex.next, label);

        # a location gets the end of the data only if all of them were written, and its answer is the result of the call
        handler.reset();
        {
            AbstractDataProvider prov = make({"path": "release-test://x"});
            prov.createRecord(rec);
            t.assertEq(0, handler.opened, label + ": opened when the data are written");
            prov.commit();
            t.assertEq(1, handler.opened, label);
            t.assertGt(0, handler.stream.size, label);
            t.assertEq(1, handler.stream.closed, label + ": the end of the data");
        }
        handler.stream = new ReleaseTestOutputStream(True);
        ex = getError(sub () {
            AbstractDataProvider prov = make({"path": "release-test://x"});
            prov.createRecord(rec);
            prov.commit();
        });
        t.assertRegex("no space for the test|Failed to save", ex.desc, label);
        t.assertEq(0, handler.stream.closed, label + ": no end of the data");
        handler.stream = new ReleaseTestOutputStream(False);
        handler.io_error = <ExceptionInfo>{"err": "TEST-ANSWER", "desc": "refused"};
        ex = getError(sub () {
            AbstractDataProvider prov = make({"path": "release-test://x"});
            prov.createRecord(rec);
            prov.commit();
        });
        t.assertEq("TEST-ANSWER", ex.err, label);

        # a file in a directory that does not exist
        AbstractDataProvider prov = make({"path": dir + "/none/file"});
        prov.createRecord(rec);
        t.assertThrows("FILE-OPEN2-ERROR", \prov.commit());
        t.assertNothing(getError(sub () { delete prov; }), label);
    }

    # code of the output can call the provider while the data are written: they are written once, and no call fails
    private checkReentry(string label, code make) {
        BinaryOutputStream control();
        use(make, {"stream": control}, sub (AbstractDataProvider prov) {
            prov.createRecord(rec);
            prov.commit();
        });
        # the data can hold the time, so their size is compared
        int size = control.getData().size();
        foreach string method in ("commit", "rollback", "finishCreate") {
            string l = sprintf("%s: %s() while the data are written", label, method);
            ReleaseTestOutputStream os(False);
            use(make, {"stream": os}, sub (AbstractDataProvider prov) {
                prov.createRecord(rec);
                os.on_first_write = sub () { call_object_method(prov, method); };
                on_exit remove os.on_first_write;
                t.assertNothing(getError(\prov.commit()), l);
                t.assertNothing(getError(\prov.commit()), l + ", and commit() again");
            });
            t.assertEq(1, os.reentered, l);
            t.assertTrue(os.size > size / 2 && os.size < size * 3 / 2,
                sprintf("%s: %d bytes, expected about %d", l, os.size, size));
        }
    }

    # the location belongs to the code that creates the provider
    private checkCreator(string label, code make) {
        string name = "release-creator";
        string path = dir + "/" + name;
        on_exit {
            unlink(path);
            # made only if the location is not bound at the creation
            unlink(name);
        }
        # the directory in force at the creation
        {
            string cwd = getcwd();
            AbstractDataProvider prov;
            {
                chdir(dir);
                on_exit chdir(cwd);
                prov = make({"path": name});
            }
            prov.createRecord(rec);
            prov.commit();
            t.assertTrue(is_file(path), label + ": the directory of the creator");
            t.assertFalse(is_file(name), label + ": the directory of the creator");
            unlink(path);
        }

        # code whose sandbox refuses the directory completes a provider that was lent to it
        foreach string method in ("commit", "finishCreate") {
            AbstractDataProvider prov = make({"path": path});
            prov.createRecord(rec);
            string other = dir + "/other";
            mkdir(other);
            on_exit rmdir(other);
            SandboxManager::callWithFilesystemRoot(other, QSEC_READ | QSEC_WRITE | QSEC_CREATE, sub () {
                t.assertThrows("FILESYSTEM-ACCESS-DENIED", sub () { File f(); f.open2(path, O_CREAT | O_WRONLY); });
                call_object_method(prov, method);
            });
            t.assertTrue(is_file(path), label + ": " + method + "() of the borrower");
            unlink(path);
        }
    }

    # returns the error code of the provider for a copy
    private static string getCopyError(AbstractDataProvider prov) {
        try {
            prov.copy();
        } catch (hash<ExceptionInfo> ex) {
            return ex.err =~ /^[A-Z]+-WRITE-ERROR$/ && ex.desc =~ /cannot be copied/ ? ex.err : "another error: " + ex.err;
        }
        return "no error";
    }

    # a copy would share the output: it is refused, and leaves the output and the records as they are
    private checkCopies(string label, code make) {
        string path = dir + "/release-output";
        on_exit {
            unlink(path);
        }
        writeBefore(path);
        AbstractDataProvider prov = make({"path": path});
        int records = 0;
        LentClientCloseTest::checkCopies(t, label, prov, getCopyError(prov), sub (string desc) {
            if (one_record && records) {
                # the owner still has its record
                t.assertThrows("CREATE-RECORD-ERROR", "holds one", \prov.createRecord(), rec, desc);
            } else {
                prov.createRecord(rec);
                ++records;
            }
            t.assertEq(binary(Before), File::readBinaryFile(path), desc + ": nothing is written");
        });
        call_object_method(prov, "commit");
        t.assertNeq(binary(Before), File::readBinaryFile(path), label + ": the owner writes its records");
        if (one_record) {
            t.assertEq(1, records);
        } else {
            t.assertGt(1, records);
        }
        t.assertNothing(getError(sub () { delete prov; }), label);
    }

    # makes a provider, calls the code with it, and releases it; the provider must not be referenced any more afterwards
    private use(code make, hash<auto> opts, *code action) {
        AbstractDataProvider prov = make(opts);
        if (action) {
            action(prov);
        }
        delete prov;
    }

    # the calls that get information about a provider
    private describe(AbstractDataProvider prov) {
        t.assertGt(0, prov.getInfo().size());
        prov.getRecordType();
        prov.getName();
    }

    # the calls that complete a provider's output
    private hash<string, code> getCompletions() {
        return {
            "commit()": sub (AbstractDataProvider prov) { call_object_method(prov, "commit"); },
            "finishCreate()": sub (AbstractDataProvider prov) { t.assertEq(NOTHING, prov.finishCreate()); },
        };
    }

    private checkPath(string label, code make) {
        string path = dir + "/release-output";
        on_exit {
            unlink(path);
        }
        foreach hash<auto> i in ({
            "released": NOTHING,
            "described and released": \describe(),
        }.pairIterator()) {
            writeBefore(path);
            use(make, {"path": path}, i.value);
            t.assertEq(binary(Before), File::readBinaryFile(path), label + " " + i.key + ": the file is unchanged");
            unlink(path);
            use(make, {"path": path}, i.value);
            t.assertFalse(is_file(path), label + " " + i.key + ": no file is made");
        }

        # completed without a record: the file is written once, and the release does not write it again
        foreach hash<auto> i in (getCompletions().pairIterator()) {
            writeBefore(path);
            use(make, {"path": path}, sub (AbstractDataProvider prov) {
                i.value(prov);
                binary data = File::readBinaryFile(path);
                t.assertNeq(binary(Before), data, label + " " + i.key + " without a record writes the file");
                t.assertEq(empty_without_records, !data);
                writeBefore(path);
            });
            t.assertEq(binary(Before), File::readBinaryFile(path),
                label + " " + i.key + ": the release writes nothing more");
        }

        # with a record, the output is written when it is completed, not with the record
        foreach hash<auto> i in (getCompletions().pairIterator()) {
            writeBefore(path);
            use(make, {"path": path}, sub (AbstractDataProvider prov) {
                prov.createRecord(rec);
                t.assertEq(binary(Before), File::readBinaryFile(path), label + ": the record alone writes nothing");
                i.value(prov);
                binary data = File::readBinaryFile(path);
                t.assertNeq(binary(Before), data, label + " " + i.key + " with a record writes the file");
                t.assertGt(0, data.size());
            });
        }
    }

    private checkStream(string label, code make) {
        foreach hash<auto> i in ({
            "released": NOTHING,
            "described and released": \describe(),
        }.pairIterator()) {
            BinaryOutputStream os();
            use(make, {"stream": os}, i.value);
            t.assertEq(0, os.getData().size(), label + " " + i.key + ": the stream gets nothing");
        }
        foreach hash<auto> i in (getCompletions().pairIterator()) {
            BinaryOutputStream os();
            use(make, {"stream": os}, sub (AbstractDataProvider prov) {
                i.value(prov);
                t.assertEq(empty_without_records, !os.getData(), label + " " + i.key + " writes the stream");
            });
            t.assertEq(0, os.getData().size(), label + " " + i.key + ": the release writes nothing more");
            use(make, {"stream": os}, sub (AbstractDataProvider prov) {
                prov.createRecord(rec);
                i.value(prov);
                t.assertGt(0, os.getData().size(), label + " " + i.key + " with a record writes the stream");
            });
        }
    }

    # without a path or stream there is nothing to write; the data is returned by finishCreate()
    private checkData(string label, code make) {
        use(make, {});
        use(make, {}, \describe());
        use(make, {}, sub (AbstractDataProvider prov) {
            hash<auto> output = prov.finishCreate();
            t.assertEq((0, empty_without_records), (output.record_count, !output.data), label + " without a record");
        });
        use(make, {}, sub (AbstractDataProvider prov) {
            prov.createRecord(rec);
            hash<auto> output = prov.finishCreate();
            t.assertEq((1, False), (output.record_count, !output.data), label + " with a record");
        });
    }

    # a pipeline that submits no records still flushes and finishes the provider, producing the same file or stream
    # output as an explicit finishCreate() without records (qore#9611, qore#10273)
    private checkPipeline(string label, code make) {
        string path = dir + "/release-pipeline";
        on_exit {
            unlink(path);
        }
        # existing file and missing file
        foreach bool existed in (True, False) {
            string mode = existed ? "existing file" : "missing file";
            if (existed) {
                writeBefore(path);
            } else {
                unlink(path);
            }
            use(make, {"path": path}, sub (AbstractDataProvider prov) {
                ReleaseTestPipelineSink sink(prov);
                DataProviderPipeline pipe(<PipelineOptionInfo>{"name": "empty-pipeline"});
                pipe.append(sink);
                pipe.submit(new DefaultRecordIterator(new ListIterator(())));
                pipe.waitDone();
                t.assertEq(0, pipe.getInfo().record_count, label + " 0-record pipeline (" + mode + ")");
                t.assertEq((0, 1), (sink.submitted, sink.flushed),
                    label + " 0-record pipeline (" + mode + "): flushed once with 0 records");
                t.assertTrue(is_file(path), label + " 0-record pipeline (" + mode + "): file written");
                binary data = File::readBinaryFile(path);
                if (existed) {
                    t.assertNeq(binary(Before), data,
                        label + " 0-record pipeline (" + mode + "): replaces existing file");
                }
                t.assertEq(empty_without_records, !data,
                    label + " 0-record pipeline (" + mode + "): expected emptiness");
                writeBefore(path);
            });
            t.assertEq(binary(Before), File::readBinaryFile(path),
                label + " 0-record pipeline (" + mode + "): release writes nothing more");
        }

        # stream output (synchronous pipeline: BinaryOutputStream is bound to the creating thread)
        BinaryOutputStream os();
        use(make, {"stream": os}, sub (AbstractDataProvider prov) {
            ReleaseTestPipelineSink sink(prov);
            DataProviderPipeline pipe(<PipelineOptionInfo>{"name": "empty-pipeline-stream", "synchronous": True});
            pipe.append(sink);
            pipe.submit(new DefaultRecordIterator(new ListIterator(())));
            pipe.waitDone();
            t.assertEq(0, pipe.getInfo().record_count, label + " 0-record pipeline (stream)");
            t.assertEq((0, 1), (sink.submitted, sink.flushed),
                label + " 0-record pipeline (stream): flushed once with 0 records");
            t.assertEq(empty_without_records, !os.getData(),
                label + " 0-record pipeline (stream): expected emptiness");
        });
        t.assertEq(0, os.getData().size(), label + " 0-record pipeline (stream): release writes nothing more");
    }
}

#! A pipeline sink that writes submitted records to a provider and finishes it on flush (qore#9611)
class ReleaseTestPipelineSink inherits DataProvider::AbstractDataProcessor {
    public {
        int submitted = 0;
        int flushed = 0;
    }

    private {
        AbstractDataProvider prov;
    }

    constructor(AbstractDataProvider prov) {
        self.prov = prov;
    }

    private submitImpl(code enqueue, auto _data) {
        ++submitted;
        prov.createRecord(_data);
    }

    private flushImpl(code enqueue) {
        ++flushed;
        prov.finishCreate();
    }

    private bool supportsBulkApiImpl() {
        return False;
    }
}

#! A stream that counts, or takes no data
class ReleaseTestOutputStream inherits OutputStream {
    public {
        #! The number of calls of write()
        int calls = 0;

        #! The number of bytes
        int size = 0;

        #! The number of calls of close()
        int closed = 0;

        #! Called by the first call of write(), if set
        *code on_first_write;

        #! The number of calls of on_first_write
        int reentered = 0;
    }

    private {
        bool refuse;
    }

    constructor(bool refuse) {
        self.refuse = refuse;
    }

    write(binary data) {
        ++calls;
        if (refuse) {
            throw "TEST-STREAM-ERROR", "no space for the test";
        }
        if (on_first_write && !reentered) {
            ++reentered;
            on_first_write();
        }
        size += data.size();
    }

    close() {
        ++closed;
    }
}

#! A location whose stream the test can look at
class ReleaseTestHandler inherits AbstractFileLocationHandler {
    public {
        ReleaseTestOutputStream stream(False);

        #! The number of times that the location was opened
        int opened = 0;

        #! The error of the background output, such as the answer of a server
        *hash<ExceptionInfo> io_error;
    }

    reset() {
        stream = new ReleaseTestOutputStream(False);
        opened = 0;
        remove io_error;
    }

    private OutputStreamWrapper getOutputStreamImpl(string scheme, string location, *hash<auto> opts) {
        ++opened;
        OutputStreamWrapper w(stream, new WaitGroup());
        if (io_error) {
            w.setIoError(io_error);
        }
        return w;
    }

    private string getTextFileImpl(string scheme, string location, *hash<auto> opts) {
        throw "UNSUPPORTED";
    }

    private binary getBinaryFileImpl(string scheme, string location, *hash<auto> opts) {
        throw "UNSUPPORTED";
    }

    private StreamReader getStreamReaderImpl(string scheme, string location, *hash<auto> opts) {
        throw "UNSUPPORTED";
    }

    private InputStream getBinaryStreamImpl(string scheme, string location, *hash<auto> opts) {
        throw "UNSUPPORTED";
    }

    private AbstractPollOperation getIoPollerForLocationImpl(string scheme, string location, *hash<auto> opts) {
        throw "UNSUPPORTED";
    }

    private writeFileImpl(string scheme, string location, data contents, *hash<auto> opts) {
        throw "UNSUPPORTED";
    }

    private hash<string, hash<FileHandlerOptionInfo>> getReadOptionsImpl() {
        return cast<hash<string, hash<FileHandlerOptionInfo>>>({});
    }

    private hash<string, hash<FileHandlerOptionInfo>> getWriteOptionsImpl() {
        return cast<hash<string, hash<FileHandlerOptionInfo>>>({});
    }
}
