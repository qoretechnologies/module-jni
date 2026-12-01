# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o. MIT license.

public namespace ExcelDataProvider {
#! Inputs of the Excel template actions
public class ExcelTemplateRequestType inherits HashDataType {
    public {
        const SourceFields = {
            "template_data": {
                "display_name": "Template Data", "short_desc": "Original XLSX bytes",
                "type": AbstractDataProviderTypeMap."*base64binary",
                "desc": "An XLSX template supplied as bytes. Provide exactly one of template_data and template_path.",
            },
            "template_path": {
                "display_name": "Template Location", "short_desc": "Location of the original XLSX",
                "type": StringOrNothingType,
                "desc": "A location readable through FileLocationHandler, as an alternative to template_data.",
            },
        };
        const FillFields = SourceFields + {
            "mappings": {
                "display_name": "Field Mappings", "short_desc": "Values keyed by target name",
                "type": AutoHashType,
                "desc": "Map each named cell to a scalar and each table to records keyed by column name.",
            },
            "path": {
                "display_name": "Output Location", "short_desc": "Optional destination for the rendered XLSX",
                "type": StringOrNothingType,
                "desc": "Write the completed XLSX to this FileLocationHandler location.",
            },
        };
    }

    constructor(bool fill) : HashDataType(AutoHashType, fill ? "ExcelTemplateFillRequest" : "ExcelTemplateInspectRequest") {
        addQoreFields(fill ? FillFields : SourceFields);
    }
}

#! Describes the mapping names and accepted scalar types of an XLSX template
public class ExcelTemplateTargetsType inherits HashDataType {
    constructor() : HashDataType(AutoHashType, "ExcelTemplateTargets") {
        addQoreFields({
            "targets": {
                "display_name": "Writable Targets",
                "type": AutoHashType,
                "desc": "Mapping names with their kind, worksheet, cell address or range, and table column names.",
            },
            "value_types": {
                "display_name": "Supported Value Types",
                "type": new Type("list<string>"),
                "desc": "Scalar types accepted for named cells and table columns.",
            },
        });
    }
}

#! Discovers writable targets in an XLSX template
public class ExcelInspectTemplateDataProvider inherits AbstractDataProvider {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "inspect-template", "desc": "Inspect an XLSX template",
            "type": "ExcelInspectTemplateDataProvider", "supports_request": True,
        };
        const RequestType = new ExcelTemplateRequestType(False);
        const ResponseType = new ExcelTemplateTargetsType();
    }

    constructor(*hash<auto> options) {
        # Java workbook processing uses uncontrolled APIs.
        DataProviderActionCatalog::checkSandboxAccess(ExcelDataProvider::AppName);
    }

    string getName() { return ProviderInfo.name; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private *AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }

    private binary readTemplate(hash<auto> req) {
        DataProviderActionCatalog::checkSandboxAccess(ExcelDataProvider::AppName);
        if (exists req.template_data == exists req.template_path) {
            throw "EXCEL-TEMPLATE-ERROR", "provide exactly one of template_data and template_path";
        }
        int limit = 16 * 1024 * 1024;
        if (exists req.template_data) {
            if (req.template_data.size() > limit) {
                throw "EXCEL-TEMPLATE-ERROR", "XLSX template exceeds 16 MiB";
            }
            return req.template_data;
        }
        Priv::check_request_location(getName(), "template_path", req.template_path);
        InputStream stream = FileLocationHandler::getBinaryStreamFromLocation(req.template_path);
        binary bytes;
        while (*binary chunk = stream.read(65536)) {
            if (bytes.size() + chunk.size() > limit) {
                throw "EXCEL-TEMPLATE-ERROR", "XLSX template exceeds 16 MiB";
            }
            bytes += chunk;
        }
        return bytes;
    }

    private hash<auto> doRequestImpl(auto req, *hash<auto> request_options) {
        binary data = readTemplate(req);
        try {
            return ExcelTemplate::inspect(data);
        } catch (hash<ExceptionInfo> ex) {
            throw "EXCEL-TEMPLATE-ERROR", ex.desc;
        }
    }
}

#! Fills named cells and tables in an XLSX template
public class ExcelFillTemplateDataProvider inherits ExcelInspectTemplateDataProvider {
    public {
        const FillProviderInfo = <DataProviderInfo>{
            "name": "fill-template", "desc": "Fill an XLSX template",
            "type": "ExcelFillTemplateDataProvider", "supports_request": True,
        };
        const FillRequestType = new ExcelTemplateRequestType(True);
    }

    constructor(*hash<auto> options) : ExcelInspectTemplateDataProvider(options) {
        # Java workbook processing uses uncontrolled APIs.
        DataProviderActionCatalog::checkSandboxAccess(ExcelDataProvider::AppName);
    }

    string getName() { return FillProviderInfo.name; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return FillProviderInfo; }
    private *AbstractDataProviderType getRequestTypeImpl() { return FillRequestType; }
    private *AbstractDataProviderType getResponseTypeImpl() { return GeneratedDataOutputDataType; }

    private hash<auto> doRequestImpl(auto req, *hash<auto> request_options) {
        binary data = readTemplate(req);
        hash<auto> rendered;
        try {
            rendered = ExcelTemplate::fill(data, req.mappings);
        } catch (hash<ExceptionInfo> ex) {
            throw "EXCEL-TEMPLATE-ERROR", ex.desc;
        }
        if (exists req.path) {
            Priv::check_request_location(getName(), "path", req.path);
            OutputStreamWrapper os = FileLocationHandler::getOutputStreamForLocation(req.path);
            on_exit os.waitForIo();
            on_exit os.close();
            os.write(rendered.data);
        }
        return rendered;
    }
}
}
