# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FlywayDataProvider module definition

/** FlywayInfoDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FlywayDataProvider module
public namespace FlywayDataProvider {
#! Data provider for retrieving Flyway migration information
/** Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the Flyway runner, whose
    configuration has the database credentials of their creator; the members that hold them are \c transient
    (qore#7944).

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_FILESYSTEM) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
*/
public class FlywayInfoDataProvider inherits DataProvider::AbstractDataProvider {
    #! Refuses the serialization of the object (qore#7944)
    /** The object holds a connection or client authenticated with the credentials of its creator, or the options
        with them; the members that hold them are \c transient, so they are never serialized, and an object restored
        without them could not work, so serialization is refused; a data provider is created again instead

        @throw SERIALIZATION-ERROR always
    */
    private:internal *hash<auto> serializeMembers(*hash<auto> members) {
        throw "SERIALIZATION-ERROR", sprintf("a data provider of the %s module (class %y) cannot be serialized, as it "
            "holds a connection or client authenticated with the credentials of its creator; create a new data "
            "provider instead", "flyway", self.className());
    }

    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "info",
            "desc": "Data provider for retrieving Flyway migration information",
            "supports_read": True,
            "supports_search_expressions": True,
            "expressions": AbstractDataProvider::GenericExpressions,
            "has_record": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            "name", "desc", "supports_read", "supports_search_expressions",
        });

        #! Record field descriptions
        const RecordFields = {
            "version": {
                "display_name": "Version",
                "short_desc": "The migration version",
                "desc": "The version of the migration",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "description": {
                "display_name": "Description",
                "short_desc": "The migration description",
                "desc": "The description of the migration",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "type": {
                "display_name": "Type",
                "short_desc": "The migration type",
                "desc": "The type of the migration (e.g. SQL, JDBC, BASELINE)",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "state": {
                "display_name": "State",
                "short_desc": "The migration state",
                "desc": "The current state of the migration (e.g. PENDING, SUCCESS, FAILED)",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "installedOn": {
                "display_name": "Installed On",
                "short_desc": "The date/time the migration was installed",
                "desc": "The date and time when the migration was applied to the database",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "executionTime": {
                "display_name": "Execution Time",
                "short_desc": "The execution time in milliseconds",
                "desc": "The execution time of the migration in milliseconds",
                "type": AbstractDataProviderTypeMap."*int",
            },
        };
    }

    private:internal {
        # private:internal: the runner's Flyway configuration holds the database credentials of the provider's
        # creator, so subclasses, which restricted code can declare, cannot read it (qore#7944)
        #! The Flyway runner
        transient QoreFlywayRunner runner;
        #! The JDBC URL of the runner, by which the credentials in Flyway's errors are masked (qore#9296)
        transient *string url;
    }

    #! Creates the object from the runner
    /** @param runner the Flyway runner
        @param url the JDBC URL of the runner, by which the credentials in Flyway's errors are masked
    */
    constructor(QoreFlywayRunner runner, *string url) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(FlywayDataProvider::AppName);
        self.runner = runner;
        self.url = url;
    }

    string getName() {
        return "info";
    }

    #! Returns data provider static info
    hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        @return an iterator for matching records
    */
    private AbstractDataProviderRecordIterator searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        # Flyway's error can name the URL: it is given with its credentials masked (qore#9296)
        auto records = Priv::ConnectionUrlMasker::call(auto sub () { return runner.info(); }, url);
        return new DefaultRecordIterator(new ListIterator(records), where_cond, search_options,
            getRecordType());
    }

    #! Returns the description of the record type, if any
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return map {$1.key: new QoreDataField($1.key, $1.value.desc, $1.value.type)},
            RecordFields.pairIterator();
    }
}
}
