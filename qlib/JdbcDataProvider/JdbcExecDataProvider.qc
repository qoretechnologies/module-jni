# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JdbcDataProvider module definition

/** JdbcExecDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the JdbcDataProvider module
public namespace JdbcDataProvider {
#! Data provider for executing JDBC SQL statements (INSERT, UPDATE, DELETE, DDL)
/** Every result of the SQL is read, so that the errors of all statements are raised (some JDBC drivers, such as
    the SQL Server driver, report the error of a later statement only when its result is reached).  The
    \c affected_rows value is the total of the update counts of all statements; the rows of any result set are read
    and discarded.

    Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the query executor, which uses the
    open JDBC connection of their creator; the members that hold them are \c transient (qore#7944).

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_DATABASE) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
*/
public class JdbcExecDataProvider inherits DataProvider::AbstractDataProvider {
    #! Refuses the serialization of the object (qore#7944)
    /** The object holds a connection or client authenticated with the credentials of its creator, or the options
        with them; the members that hold them are \c transient, so they are never serialized, and an object restored
        without them could not work, so serialization is refused; a data provider is created again instead

        @throw SERIALIZATION-ERROR always
    */
    private:internal *hash<auto> serializeMembers(*hash<auto> members) {
        throw "SERIALIZATION-ERROR", sprintf("a data provider of the %s module (class %y) cannot be serialized, as it "
            "holds a connection or client authenticated with the credentials of its creator; create a new data "
            "provider instead", "jdbc-dp", self.className());
    }

    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "exec",
            "desc": "Data provider for executing SQL statements (INSERT, UPDATE, DELETE, DDL) via JDBC",
            "supports_request": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            "name", "desc", "supports_request",
        });

        #! Request fields
        const RequestFields = {
            "sql": {
                "display_name": "SQL Statement",
                "short_desc": "The SQL statement to execute",
                "desc": "The SQL statement to execute against the database (INSERT, UPDATE, DELETE, "
                    "DDL, etc.)",
                "type": AbstractDataProviderTypeMap."string",
            },
            "args": {
                "display_name": "Statement Arguments",
                "short_desc": "Optional list of statement parameter values",
                "desc": "An optional list of parameter values for prepared statement placeholders "
                    "in the SQL statement",
                "type": AbstractDataProviderTypeMap."*list",
            },
        };

        #! Response fields
        const ResponseFields = {
            "affected_rows": {
                "display_name": "Affected Rows",
                "short_desc": "The number of rows affected by the statement",
                "desc": "The number of rows affected by the SQL statement",
                "type": AbstractDataProviderTypeMap."int",
            },
            "success": {
                "display_name": "Success",
                "short_desc": "Whether the statement executed successfully",
                "desc": "Whether the SQL statement executed successfully",
                "type": AbstractDataProviderTypeMap."bool",
            },
        };
    }

    private:internal {
        # private:internal: it uses the JDBC connection of the provider's creator, so subclasses, which restricted
        # code can declare, cannot read it (qore#7944)
        #! The query executor
        transient JdbcQueryExecutor executor;
    }

    #! Creates the object from the executor
    constructor(JdbcQueryExecutor executor) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(JdbcDataProvider::AppName);
        self.executor = executor;
    }

    string getName() {
        return "exec";
    }

    #! Returns data provider static info
    hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Makes a request and returns the response
    /** @param req the request info with "sql" and optional "args" keys
        @param request_options the request options; will be processed by validateRequestOptions()

        @return a hash with "affected_rows" and "success" keys
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string sql = req.sql;
        int affected;
        if (req.args) {
            affected = executor.executeUpdateWithParams(sql, req.args);
        } else {
            affected = executor.executeUpdate(sql);
        }
        return {
            "affected_rows": affected,
            "success": True,
        };
    }

    #! Returns the description of a successful request message, if any
    /** @return the request type for this provider
    */
    private *AbstractDataProviderType getRequestTypeImpl() {
        return (new HashDataType("JdbcExecRequest")).addQoreFields(RequestFields);
    }

    #! Returns the description of a response message, if this object represents a response message
    /** @return the response type for this response message
    */
    private *AbstractDataProviderType getResponseTypeImpl() {
        return (new HashDataType("JdbcExecResponse")).addQoreFields(ResponseFields);
    }
}
}
