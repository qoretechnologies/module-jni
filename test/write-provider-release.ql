# -*- mode: qore; indent-tabs-mode: nil -*-

/*  write-provider-release.ql Copyright 2026 Qore Technologies, s.r.o.

    Shared checks of the write data providers that write a file or stream when they are finished: a provider that is
    released without a record leaves its output as it was (qore#10273)
*/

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
    }

    constructor(Test t, string dir, code make, code make_derived, hash<auto> rec, bool empty_without_records = False) {
        self.t = t;
        self.dir = dir;
        self.make = make;
        self.make_derived = make_derived;
        self.rec = rec;
        self.empty_without_records = empty_without_records;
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
        }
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
}
