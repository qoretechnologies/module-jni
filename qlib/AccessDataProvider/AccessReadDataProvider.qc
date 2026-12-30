# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore AccessReadDataProvider class definition

/*  AccessReadDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Provides a data provider for reading Access databases (.mdb/.accdb format)
public class AccessReadDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "AccessReadDataProvider",
            "supports_read": True,
            "supports_search_expressions": True,
            "expressions": AbstractDataProvider::GenericExpressions,
            "has_record": True,
            "supports_children": True,
            "constructor_options": ConstructorOptions,
            "search_options": SearchOptions,
            "children_can_support_records": True,
        };

        #! Search options
        const SearchOptions = GenericRecordSearchOptions{"requires_result", "max_records"} + {
            "limit": <DataProviderOptionInfo>{
                "display_name": "Record Limit",
                "short_desc": "The maximum number of records to return",
                "type": AbstractDataProviderType::get(IntType),
                "desc": "The maximum number of records to return",
            },
        };

        #! Constructor options
        const ConstructorOptions = {
            "data": <DataProviderOptionInfo>{
                "display_name": "Input Data",
                "short_desc": "Access database data to process",
                "type": AbstractDataProviderTypeMap."data",
                "desc": "Access database data to process; conflicts with `path`",
            },
            "path": <DataProviderOptionInfo>{
                "display_name": "Access Input Path",
                "short_desc": "The path to the Access database file",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The path to the Access database file; mutually exclusive with `data`; "
                    "resolved with a call to "
                    "[FileLocationHandler::getBinaryFileFromLocation()](https://qoretechnologies.com/"
                    "manual/qorus/current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html"
                    "#a29c2338efc901a6b8f24542505e2a094)",
                "example_value": "/path/to/database.accdb",
            },
            "table_name": <DataProviderOptionInfo>{
                "display_name": "Table Name",
                "short_desc": "The name of the table to read",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The name of the table to read; if not provided, use child providers to access tables",
                "example_value": "Users",
            },
        };
    }

    private:internal {
        #! the members that are never taken from serialized data
        const DeserializationOwnMembers = ("temp_path", "temp_file", "it");

        # private:internal: a subclass, which code restricted from the file system can declare, cannot read or
        # change them (qore#7811)
        #! The path to the database file (or temp file path)
        *string db_path;

        #! Binary data for temp file creation
        *binary db_data;

        #! the iterator object
        transient AccessIterator it;

        #! The name of the object
        string name;

        #! The table name to iterate
        *string table_name;

        #! dummy iterator
        bool dummy;

        #! The temporary file of a database given as data, created once when it is first needed (qore#6954)
        /** Its path is never given to the calling code; it is removed when the object is destroyed
        */
        transient *FsUtil::TmpFile temp_file;
    }

    #! Creates the AccessReadDataProvider with the input data path and optionally an option hash
    /** @param path the path to the Access database file
        @param opts a hash of optional options

        @throw ACCESS-READ-OPTION-ERROR invalid or unknown option; invalid data type for option
    */
    constructor(string path, *hash<auto> opts) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(AccessDataProvider::AppName);
        *hash<auto> copts = checkOptions("ACCESS-READ-OPTION-ERROR", ConstructorOptions, opts);
        # the path names a local file that Java opens (qore#7811)
        Priv::check_path_option();
        db_path = path;
        name = path;
        table_name = copts.table_name;
    }

    #! Creates the object from constructor options
    /**
        @throw ACCESS-READ-OPTION-ERROR invalid or unknown option; invalid data type for option
    */
    constructor(*hash<auto> options) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(AccessDataProvider::AppName);
        *hash<auto> copts = checkOptions("ACCESS-READ-OPTION-ERROR", ConstructorOptions, options);
        table_name = copts.table_name;
        if (copts.path) {
            if (copts.data) {
                error("ACCESS-READ-OPTION-ERROR", "cannot provide both \"data\" and \"path\" options; use either "
                    "one or the other");
            }
            # the path names a local file that Java opens (qore#7811)
            Priv::check_path_option();
            db_path = copts.path;
            name = copts.path;
        } else if (copts.data) {
            # Store binary data for writing to temp file when iterator is created
            db_data = copts.data;
            name = "access-data";
        }
        if (!db_path && !db_data) {
            # create a dummy iterator with no input
            name = "access";
            dummy = True;
        }
    }

    private:internal {
        #! The unique hash of the object that made the temporary file, if any, and removes it
        /** Copied with the other members: a copy uses the file of the original, which its destructor leaves, but
            removes one that it made itself
        */
        transient *string temp_file_owner;
    }

    #! Destructor - clean up temp file if created
    destructor() {
        if (temp_file_owner == self.uniqueHash()) {
            cleanupTempFile();
        }
    }

    #! Assigns the members of the object after deserialization (qore#7811)
    /** No constructor runs for a deserialized object, so a database path of the serialized data is checked here as
        the \c path option of the calling code is; the temporary file and the iterator are the object's own, which it
        creates when it needs them, never the serialized data's, as the object deletes its temporary file

        @throw PERMISSION-DENIED the serialized data names a database path, and the calling code is restricted from the
        \c FILESYSTEM functional domain
    */
    private:internal deserializeMembers(hash<auto> members) {
        if (exists members.db_path) {
            Priv::check_path_option();
        }
        self += members - DeserializationOwnMembers;
    }

    #! Removes the temporary file, if one was created
    private:internal cleanupTempFile() {
        Priv::TempDatabase::release(\temp_file);
    }

    #! Returns the object name
    string getName() {
        return name;
    }

    #! Returns the path to the database file, creating a temp file from binary data if needed
    /** Synchronized, so that threads that use the object at the same time create one temporary file, which no other
        thread replaces while it is in use (qore#6954)
    */
    private:internal synchronized string getDbPath() {
        if (db_path) {
            return db_path;
        }
        if (db_data) {
            # the data is written to a temporary file of the module once, also for a caller restricted from the file
            # system (qore#6954)
            if (!temp_file) {
                temp_file = Priv::TempDatabase::make(db_data);
                temp_file_owner = self.uniqueHash();
            }
            return temp_file.path;
        }
        throw "ACCESS-READ-OPTION-ERROR", "no path or data provided";
    }

    #! Common setup code
    private:internal checkIterator() {
        if (it) {
            return;
        }
        if (!table_name) {
            throw "ACCESS-READ-OPTION-ERROR", "table_name option is required for direct iteration; use child "
                "providers to browse tables";
        }
        it = new AccessIterator(getDbPath(), table_name);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()
    */
    private AbstractDataProviderRecordIterator searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        checkIterator();
        return new DefaultRecordIterator(it, where_cond, search_options, getRecordType());
    }

    #! Returns the description of the record type, if any
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        if (dummy) {
            return {};
        }
        checkIterator();
        return map {
            $1: new QoreDataField($1, "Access table column " + $1, AbstractDataProviderType::anyDataType)
        }, it.getColumnNames();
    }

    #! Returns a list of child data provider names, if any
    /** @return a list of child data provider names (table names), if any
    */
    private *list<string> getChildProviderNamesImpl() {
        if (dummy) {
            return;
        }
        return AccessIterator::getTableNames(getDbPath());
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown
    */
    private *AbstractDataProvider getChildProviderImpl(string child_name) {
        *list<string> tables = getChildProviderNamesImpl();
        if (tables) {
            *hash<string, bool> table_map = map {$1: True}, tables;
            if (table_map{child_name}) {
                # a database from data is given to the child as data, as its path is the temporary file of this
                # provider, which the path constructor would check as a path of the caller (qore#7811)
                if (db_data) {
                    return new AccessTableReadDataProvider({"data": db_data, "table_name": child_name});
                }
                # the path of this object's creator (qore#7811)
                return new AccessTableReadDataProvider(getDbPath(), name, child_name, Priv::Token);
            }
        }
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
} # AccessDataProvider namespace
