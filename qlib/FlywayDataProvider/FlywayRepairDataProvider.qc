# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FlywayDataProvider module definition

/** FlywayRepairDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Data provider for repairing the Flyway schema history table
/** Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the Flyway runner, whose
    configuration has the database credentials of their creator; the members that hold them are \c transient
    (qore#7944).

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_FILESYSTEM) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
*/
public class FlywayRepairDataProvider inherits DataProvider::AbstractDataProvider {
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
            "name": "repair",
            "desc": "Data provider for repairing the Flyway schema history table by removing "
                "failed migration entries and aligning checksums",
            "supports_request": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            "name", "desc", "supports_request",
        });

        #! Request type - no input needed
        const RequestType = AbstractDataProviderTypeMap."nothing";

        #! Typed action response
        const ResponseType = FlywaySuccessOutputDataType;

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
        return "repair";
    }

    #! Returns data provider static info
    hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Makes a request and returns the response
    /** @param req the request info (ignored; no input needed)
        @param request_options the request options; will be processed by validateRequestOptions()

        @return a hash with a success field indicating the repair operation completed
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        # Flyway's error can name the URL: it is given with its credentials masked (qore#9296)
        Priv::ConnectionUrlMasker::call(auto sub () { return runner.repair(); }, url);
        return {
            "success": True,
        };
    }

    #! Returns the description of a successful request message, if any
    /** @return the request type for this provider
    */
    private *AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the description of a response message, if this object represents a response message
    /** @return the response type for this response message
    */
    private *AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }
}
}
