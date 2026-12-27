# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JdbcDataProvider module definition

/** JdbcQueryDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Data provider for executing JDBC SQL queries
/** The SQL must return one result set, whose rows are returned.  Every result after it is read, so that the
    errors of later statements are raised (some JDBC drivers, such as the SQL Server driver, report them only when
    their result is reached); a second result set raises an exception.

    Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the query executor, which uses the
    open JDBC connection of their creator; the members that hold them are \c transient (qore#7944).

    @note The credentials are protected from code restricted by parse options (such as \c PO_NO_DATABASE or
    \c PO_NO_FILESYSTEM) and from code that a restricting sandbox governs.  A sandbox that trusts the code with
    uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) lets it read the internals of objects with the
    reflection module, so it is not a credential boundary
*/
public class JdbcQueryDataProvider inherits DataProvider::AbstractDataProvider {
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
            "name": "query",
            "desc": "Data provider for executing SQL SELECT queries via JDBC",
            "supports_request": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            "name", "desc", "supports_request",
        });

        #! Request fields
        const RequestFields = {
            "sql": {
                "display_name": "SQL Query",
                "short_desc": "The SQL SELECT query to execute",
                "desc": "The SQL SELECT query to execute against the database",
                "type": AbstractDataProviderTypeMap."string",
            },
            "args": {
                "display_name": "Query Arguments",
                "short_desc": "Optional list of query parameter values",
                "desc": "An optional list of parameter values for prepared statement placeholders "
                    "in the SQL query",
                "type": AbstractDataProviderTypeMap."*list",
            },
        };

        #! Response fields
        const ResponseFields = {
            "rows": {
                "display_name": "Result Rows",
                "short_desc": "The query result rows",
                "desc": "The list of result rows returned by the SQL query, where each row is a "
                    "hash of column name to value mappings",
                "type": AbstractDataProviderTypeMap."list",
            },
            "row_count": {
                "display_name": "Row Count",
                "short_desc": "The number of rows returned",
                "desc": "The number of rows returned by the query",
                "type": AbstractDataProviderTypeMap."int",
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
        return "query";
    }

    #! Returns data provider static info
    hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Makes a request and returns the response
    /** @param req the request info with "sql" and optional "args" keys
        @param request_options the request options; will be processed by validateRequestOptions()

        @return the query results as a hash with "rows" and "row_count" keys
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string sql = req.sql;
        auto rows;
        if (req.args) {
            rows = executor.executeQueryWithParams(sql, req.args);
        } else {
            rows = executor.executeQuery(sql);
        }
        return {
            "rows": rows ?? (),
            "row_count": elements (rows ?? ()),
        };
    }

    #! Returns the description of a successful request message, if any
    /** @return the request type for this provider
    */
    private *AbstractDataProviderType getRequestTypeImpl() {
        return (new HashDataType("JdbcQueryRequest")).addQoreFields(RequestFields);
    }

    #! Returns the description of a response message, if this object represents a response message
    /** @return the response type for this response message
    */
    private *AbstractDataProviderType getResponseTypeImpl() {
        return (new HashDataType("JdbcQueryResponse")).addQoreFields(ResponseFields);
    }
}
}
