# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FlywayDataProvider module definition

/** FlywayDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Data provider for Flyway database schema migration
/** Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the Flyway runner, whose
    configuration has the database credentials of their creator; the members that hold them are \c transient
    (qore#7944).

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_FILESYSTEM) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
*/
public class FlywayDataProvider inherits DataProvider::AbstractDataProvider {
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
            "name": "flyway",
            "desc": "Parent data provider for Flyway database schema migration",
            "supports_children": True,
            "children_can_support_apis": True,
            "children_can_support_records": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "url": <DataProviderOptionInfo>{
                "display_name": "JDBC URL",
                "short_desc": "The JDBC URL for the database connection",
                "desc": "The JDBC connection URL for the database (e.g. "
                    "`jdbc:postgresql://localhost:5432/mydb`)",
                "type": AbstractDataProviderTypeMap."string",
                "sensitive": True,
                "required": True,
            },
            "user": <DataProviderOptionInfo>{
                "display_name": "Username",
                "short_desc": "The database username",
                "desc": "The username for the database connection",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
            },
            "password": <DataProviderOptionInfo>{
                "display_name": "Password",
                "short_desc": "The database password",
                "desc": "The password for the database connection",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "sensitive": True,
            },
            "locations": <DataProviderOptionInfo>{
                "display_name": "Migration Locations",
                "short_desc": "Filesystem paths to SQL migration directories",
                "desc": "A list of filesystem paths to directories containing SQL migration "
                    "files.\n\nPaths are automatically prefixed with `filesystem:` if no prefix is "
                    "given.\n\nExample: `(\"/path/to/sql/migrations\",)`",
                "type": AbstractDataProviderTypeMap."list",
            },
            "schemas": <DataProviderOptionInfo>{
                "display_name": "Schemas",
                "short_desc": "Database schemas to manage",
                "desc": "An optional list of database schema names to manage with Flyway",
                "type": AbstractDataProviderTypeMap."list",
            },
            "table": <DataProviderOptionInfo>{
                "display_name": "History Table",
                "short_desc": "The name of the Flyway schema history table",
                "desc": "The name of the Flyway schema history table; default is "
                    "`flyway_schema_history`",
                "type": AbstractDataProviderTypeMap."string",
            },
        };

        #! Child data provider names
        const ChildList = ("migrate", "info", "validate", "clean", "repair");
    }

    private:internal {
        # private:internal: the runner's Flyway configuration holds the database credentials of the provider's
        # creator, so subclasses, which restricted code can declare, cannot read it (qore#7944)
        #! The Flyway runner object
        transient QoreFlywayRunner runner;
        #! The JDBC URL of the runner, by which the credentials in Flyway's errors are masked (qore#9296)
        transient *string url;
    }

    private {
        #! The name of the provider
        string name = "flyway";
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(FlywayDataProvider::AppName);
        # code restricted from the connection's domains uses the data provider of a lent connection (qore#7811)
        Priv::check_creator();
        *hash<auto> copts = checkOptions("FLYWAY-CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (!copts.url) {
            error("FLYWAY-CONSTRUCTOR-ERROR", "the \"url\" option is required");
        }
        if (!copts.user) {
            error("FLYWAY-CONSTRUCTOR-ERROR", "the \"user\" option is required");
        }
        if (!copts.password) {
            error("FLYWAY-CONSTRUCTOR-ERROR", "the \"password\" option is required");
        }
        runner = get_flyway_runner(copts, True, Jni::org::qore::jni::jdbc_own_values_required());
        url = copts.url;
    }

    #! Creates the object from a connection object
    constructor(FlywayConnection conn, *hash<auto> options) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(FlywayDataProvider::AppName);
        # the options of the connection's creator for code that was lent the connection (qore#7811); a static
        # method of the connection proves the connection is genuine and confines the options (qore#7944)
        hash<auto> copts = FlywayConnection::getCheckedOptions(conn, options, Priv::Token);
        runner = get_flyway_runner(copts, False, FlywayConnection::hasOwnValues(conn, copts, options));
        url = copts.url;
    }

    string getName() {
        return name;
    }

    #! Returns data provider static info
    hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns a list of child data provider names, if any
    /** @return a list of child data provider names, if any
    */
    private *list<string> getChildProviderNamesImpl() {
        return ChildList;
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown

        @see getChildProviderEx()
    */
    private *DataProvider::AbstractDataProvider getChildProviderImpl(string name) {
        switch (name) {
            case "migrate":
                return new FlywayMigrateDataProvider(runner, url);
            case "info":
                return new FlywayInfoDataProvider(runner, url);
            case "validate":
                return new FlywayValidateDataProvider(runner, url);
            case "clean":
                return new FlywayCleanDataProvider(runner, url);
            case "repair":
                return new FlywayRepairDataProvider(runner, url);
        }
    }
}
}
