# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore AccessTableReadDataProvider class definition

/*  AccessTableReadDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! the AccessDataProvider namespace. All classes used in the AccessDataProvider module should be inside this namespace
public namespace AccessDataProvider {
#! Provides a data provider for reading a specific table from an Access database
public class AccessTableReadDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "AccessTableReadDataProvider",
            "supports_read": True,
            "supports_search_expressions": True,
            "expressions": AbstractDataProvider::GenericExpressions,
            "has_record": True,
            "constructor_options": AccessReadDataProvider::ConstructorOptions,
            "search_options": AccessReadDataProvider::SearchOptions,
        };
    }

    private:internal {
        # private:internal: a subclass, which code restricted from the file system can declare, cannot read or
        # change them (qore#7811)
        #! the iterator object
        transient AccessIterator i;

        #! the name of the parent data source
        string name;

        #! the name of the table
        string table_name;

        #! The temporary file of a database given as data (qore#6954)
        /** Its path is never given to the calling code; it is removed when the object is destroyed
        */
        transient *FsUtil::TmpFile temp_file;
    }

    #! Creates the AccessTableReadDataProvider with the database path, name, and table name
    /** @param db_path the path to the Access database file
        @param name the name of the parent data source
        @param table_name the name of the table to iterate
    */
    constructor(string db_path, string name, string table_name) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(AccessDataProvider::AppName);
        # the path names a local file that Java opens (qore#7811)
        Priv::check_path_option();
        self.i = new AccessIterator(db_path, table_name);
        self.name = name;
        self.table_name = table_name;
    }

    #! Creates the object for an AccessReadDataProvider with the path of its creator (qore#7811)
    constructor(string db_path, string name, string table_name, Priv::CreatorOptions token) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(AccessDataProvider::AppName);
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        self.i = new AccessIterator(db_path, table_name);
        self.name = name;
        self.table_name = table_name;
    }

    private:internal {
        #! The unique hash of the object that made the temporary file, if any, and removes it
        /** Copied with the other members, and set for a deserialized object: a copy, also one whose copy() was refused
            or ended by a limit before it started, is not this object, and its destructor leaves what the original holds
        */
        transient string owner = self.uniqueHash();
    }

    #! Destructor - clean up temp file if created
    destructor() {
        if (owner != self.uniqueHash()) {
            return;
        }
        cleanupTempFile();
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(AccessDataProvider::AppName);
        *hash<auto> copts = checkOptions("ACCESS-READ-OPTION-ERROR", AccessReadDataProvider::ConstructorOptions,
            options);
        table_name = copts.table_name;
        if (!table_name) {
            throw "ACCESS-READ-OPTION-ERROR", "table_name option is required for AccessTableReadDataProvider";
        }
        if (copts.path) {
            # the path names a local file that Java opens (qore#7811)
            Priv::check_path_option();
            i = new AccessIterator(copts.path, table_name);
            name = copts.path;
        } else if (copts.data) {
            # Jackcess requires a file: the data is written to a temporary file of the module, also for a caller
            # restricted from the file system (qore#6954)
            temp_file = Priv::TempDatabase::make(copts.data);
            try {
                i = new AccessIterator(temp_file.path, table_name);
            } catch (hash<ExceptionInfo> ex) {
                cleanupTempFile();
                rethrow;
            }
            name = "access-data";
        } else {
            throw "ACCESS-READ-OPTION-ERROR", "either \"path\" or \"data\" option is required";
        }
    }

    #! Assigns the members of the object after deserialization (qore#7811)
    /** No constructor runs for a deserialized object: the iterator, which holds the open database, and the temporary
        file, which the object deletes, are never taken from serialized data
    */
    private:internal deserializeMembers(hash<auto> members) {
        self += members - ("temp_path", "temp_file", "i");
    }

    #! Refuses the serialization of the object (qore#7944)
    /** The object reads the table with the iterator that its constructor opens on the database; the iterator is
        \c transient and the object does not reopen the database (it keeps no data, and for a database given as data
        no path), so an object restored without it could not work; serialization is refused, as it always failed on
        the iterator before, and the table provider is got from its AccessReadDataProvider again instead

        @throw SERIALIZATION-ERROR always
    */
    private:internal *hash<auto> serializeMembers(*hash<auto> members) {
        throw "SERIALIZATION-ERROR", sprintf("an Access table data provider (class %y) cannot be serialized, as it "
            "holds the open database; get it from its AccessReadDataProvider instead", self.className());
    }

    #! Removes the temporary file, if one was created
    private:internal cleanupTempFile() {
        Priv::TempDatabase::release(\temp_file);
    }

    #! Returns the object name
    string getName() {
        return table_name;
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()
    */
    private AbstractDataProviderRecordIterator searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        return new DefaultRecordIterator(i, where_cond, search_options, getRecordType());
    }

    #! Returns the description of the record type, if any
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return map {
            $1: new QoreDataField($1, "Access table " + table_name + " column " + $1,
                AbstractDataProviderType::anyDataType)
        }, i.getColumnNames();
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
}
