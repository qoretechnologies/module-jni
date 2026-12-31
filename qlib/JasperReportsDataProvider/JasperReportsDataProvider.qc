# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore JasperReportsDataProvider class definition

/*  JasperReportsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! the JasperReportsDataProvider namespace. All classes used in the JasperReportsDataProvider module should be inside this namespace
public namespace JasperReportsDataProvider {
#! Provides a data provider for generating reports from JasperReports templates
/** The records stay in memory until commit(), @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()"
    or the end of the provider; trusted code can limit them with
    @ref DataProvider::AbstractDataProcessor::setKeepLimit() "setKeepLimit()".
*/
public class JasperReportsDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "JasperReportsDataProvider",
            "supports_create": True,
            "has_record": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "template": <DataProviderOptionInfo>{
                "display_name": "Template Path",
                "short_desc": "The path to the JasperReports template file",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The path to the JasperReports template file (.jrxml; a compiled .jasper template is "
                    "refused); mutually exclusive with `template_data`; the input location is handled by a call to "
                    "[FileLocationHandler::getBinaryFileFromLocation()](https://qoretechnologies.com/"
                    "manual/qorus/current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html"
                    "#a1c17d58d4caa453b7dbe18b850ea1e6)",
            },
            "template_data": <DataProviderOptionInfo>{
                "display_name": "Template Data",
                "short_desc": "Inline binary template data",
                "type": AbstractDataProviderType::get(BinaryType),
                "desc": "Inline binary JasperReports template data (.jrxml; a compiled .jasper template is "
                    "refused); mutually exclusive with `template`",
            },
            "output_format": <DataProviderOptionInfo>{
                "display_name": "Output Format",
                "short_desc": "The report output format",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The output format for the generated report; one of `pdf`, `xlsx`, `html`, "
                    "or `csv`",
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "pdf", "display_name": "PDF",
                        "short_desc": "PDF format",
                        "desc": "Portable Document Format (PDF) using OpenPDF"},
                    <AllowedValueInfo>{"value": "xlsx", "display_name": "XLSX",
                        "short_desc": "Excel 2007+ format (.xlsx)",
                        "desc": "Excel 2007+ format (`.xlsx`) using Apache POI"},
                    <AllowedValueInfo>{"value": "html", "display_name": "HTML",
                        "short_desc": "HTML format",
                        "desc": "HTML (HyperText Markup Language) format"},
                    <AllowedValueInfo>{"value": "csv", "display_name": "CSV",
                        "short_desc": "CSV format",
                        "desc": "CSV (comma-separated values) format"},
                ),
            },
            "output_path": <DataProviderOptionInfo>{
                "display_name": "Output Path",
                "short_desc": "The path to write the generated report",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The path to write the generated report output; if not provided, use "
                    "`getData()` to retrieve the binary report data; the output location is handled "
                    "by a call to "
                    "[FileLocationHandler::getOutputStreamForLocation()](https://qoretechnologies.com/"
                    "manual/qorus/current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html"
                    "#a46f7e9cc0e76e0d7e30cae79513cd35)",
            },
            "schema": <DataProviderOptionInfo>{
                "display_name": "Avro Schema",
                "short_desc": "Optional Avro JSON schema for the data source",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "Optional Avro JSON schema string for the JasperReports data source; if "
                    "provided, the data will be serialized using the Avro schema before being "
                    "passed to the report generator",
            },
            "allow_resource_locations": <DataProviderOptionInfo>{
                "display_name": "Allow Resource Locations",
                "short_desc": "Load report resources from locations that are not constants of the template",
                "type": AbstractDataProviderType::get(BoolType),
                "desc": "If `True`, the report can load images and fonts whose location is not a constant of the "
                    "template",
                "default_value": False,
            },
        };
    }

    private:internal {
        # private:internal: a subclass, which code restricted from the file system can declare, cannot read or
        # change them (qore#7811)
        #! The JasperReports generator object; it has no template before the first report is generated
        JasperReportGenerator generator;

        #! The location of the template, if it was not given as data
        *string templateLocation;

        #! The template data, if given; released when the template is compiled
        *binary templateData;

        #! True when the generator has the compiled template
        bool templateCompiled = False;

        #! Serializes the reading and compiling of the template by reports generated at the same time
        Mutex templateLock();

        #! The output format
        string outputFormat;

        #! The output path
        *string outputPath;

        #! The name of the object
        string name;

        #! Records created count
        int created = 0;
    }

    #! Creates the JasperReportsDataProvider with a template path and output format
    /** @param templatePath the path to the JasperReports template file (.jrxml); it is read
        when the first report is generated (see @ref JasperReportsDataProvider_templates)
        @param outputFormat the output format (pdf, xlsx, html, csv)
        @param opts a hash of optional options; @a template, @a template_data and @a output_format are not allowed

        @throw JASPERREPORTS-OPTION-ERROR invalid or unknown option; conflicting options
        @throw OPTION-VALUE-ERROR invalid output format
        @throw LOCATION-ERROR invalid template or output location
        @throw PERMISSION-DENIED the calling code is restricted from the functional domains of the template location
        or of the output location
    */
    constructor(string templatePath, string outputFormat, *hash<auto> opts) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(JasperReportsDataProvider::AppName);
        JasperReportsDataProvider::checkTemplate();
        if (exists opts.template) {
            error("JASPERREPORTS-OPTION-ERROR", "cannot provide \"template\" option when template path "
                "is given as first argument");
        }
        if (exists opts.template_data) {
            error("JASPERREPORTS-OPTION-ERROR", "cannot provide \"template_data\" option when template "
                "path is given as first argument");
        }
        if (exists opts.output_format) {
            error("JASPERREPORTS-OPTION-ERROR", "cannot provide \"output_format\" option when output "
                "format is given as second argument");
        }
        # the arguments are checked as the options that they stand for
        hash<auto> copts = checkOptions("JASPERREPORTS-OPTION-ERROR", ConstructorOptions, (opts ?? {}) + {
            "template": templatePath,
            "output_format": outputFormat,
        });
        self.outputFormat = copts.output_format;
        setOutputPath(copts.output_path);
        name = templatePath;
        setTemplateLocation(templatePath);
        generator = new JasperReportGenerator(copts.allow_resource_locations ?? False);
    }

    #! Creates the object from constructor options
    /**
        @throw JASPERREPORTS-OPTION-ERROR invalid or unknown option; missing required options
        @throw LOCATION-ERROR invalid template or output location
        @throw PERMISSION-DENIED the calling code is restricted from the functional domains of the template location
        or of the output location

        @note The template is read and compiled when the first report is generated (see
        @ref JasperReportsDataProvider_templates)

        @note If \c output_path is not provided, use getData() to retrieve the report data as binary
    */
    constructor(*hash<auto> options) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(JasperReportsDataProvider::AppName);
        JasperReportsDataProvider::checkTemplate();
        *hash<auto> copts = checkOptions("JASPERREPORTS-OPTION-ERROR", ConstructorOptions, options);
        if (!copts.output_format) {
            error("JASPERREPORTS-OPTION-ERROR", "the \"output_format\" option is required");
        }
        outputFormat = copts.output_format;
        setOutputPath(copts.output_path);

        if (copts.template) {
            if (copts.template_data) {
                error("JASPERREPORTS-OPTION-ERROR", "cannot provide both \"template\" and "
                    "\"template_data\" options; use either one or the other");
            }
            name = copts.template;
            setTemplateLocation(copts.template);
        } else if (copts.template_data) {
            name = "jasperreports-data";
            templateData = copts.template_data;
        } else {
            error("JASPERREPORTS-OPTION-ERROR", "either \"template\" or \"template_data\" option is "
                "required");
        }
        generator = new JasperReportGenerator(copts.allow_resource_locations ?? False);
    }

    #! Refuses a report template to code that may not load arbitrary classes (qore#5742)
    /** Every constructor takes a template, whose expressions and scriptlets are Java code that JasperReports compiles
        and runs, so the check is made first, when the provider is created and before the template location is used.  It
        also covers the \c allow_resource_locations option, which therefore only code that can give a template can set
    */
    private static checkTemplate() {
        Jni::org::qore::jni::check_class_option("jasperreports", "template", "is a report template, whose expressions "
            "JasperReports compiles and runs as Java code");
    }

    #! Sets the location of the template, which is read when the first report is generated
    /** The code that creates the provider gives the location, so its restrictions are checked here, without reading the
        location: when the location is read, the calling code can be other code, for example the host's
    */
    private:internal setTemplateLocation(string location) {
        FileLocationHandler::checkCallerLocation(location);
        templateLocation = location;
    }

    #! Sets the location that the report is written to, if any
    /** Like the template location, it is checked for the restrictions of the code that creates the provider
    */
    private:internal setOutputPath(*string location) {
        if (location) {
            FileLocationHandler::checkCallerLocation(location, False);
        }
        outputPath = location;
    }

    #! Reads and compiles the template before the first report is generated
    /** All reports of the provider use the template that the first one read.  An error leaves the provider without a
        template, so the next report tries again.
    */
    private:internal compileTemplate() {
        AutoLock al(templateLock);
        if (templateCompiled) {
            return;
        }
        generator.setTemplate(templateData ?? FileLocationHandler::getBinaryFileFromLocation(templateLocation));
        templateCompiled = True;
        remove templateData;
    }

    #! Generates the report in the output format
    private:internal binary generateReport() {
        try {
            compileTemplate();
            return generator.generate(outputFormat);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.arg instanceof JasperTemplateException) {
                throw "JASPERREPORTS-TEMPLATE-ERROR", ex.arg.getMessage();
            }
            rethrow;
        }
    }

    #! Returns the object name
    string getName() {
        return name;
    }

    private:internal {
        #! The unique hash of the object that writes the report
        /** Copied with the other members, and set for a deserialized object: a copy, also one whose copy() was refused
            or ended by a limit before it started, is not this object, and its destructor leaves what the original holds
        */
        transient string owner = self.uniqueHash();
    }

    #! Writes the report to the output path, if one is set and commit() was not called
    /** A provider that created no record is only released: it may have been made to get information, so its template is
        not used, and the output is not changed; call commit() to write a report without records
    */
    destructor() {
        if (owner != self.uniqueHash()) {
            return;
        }
        if (created) {
            commit();
        }
    }

    #! Refused: its report has a single owner
    /** @throw JASPERREPORTS-COPY-ERROR the provider cannot be copied
    */
    copy() {
        throw "JASPERREPORTS-COPY-ERROR", sprintf("a %s cannot be copied: its report has a single owner",
            self.className());
    }

    #! Creates a single record (data row) for the report
    /** @param rec the data record to add to the report
        @param create_options no options are currently supported

        @return the record created (echoes back the input)
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        if (keep_limited) {
            keepValue("jasperreports", rec);
            on_error cancelKeptRecord();
            generator.addRecord(rec);
            acceptKeptRecord();
        } else {
            generator.addRecord(rec);
        }
        ++created;
        return rec;
    }

    #! Commits (generates) the report and writes to output_path if provided
    /** Call this method when you are done adding records to generate the report.
        This is also called automatically in the destructor if records were created.

        @throw JASPERREPORTS-TEMPLATE-ERROR the template is not JRXML source in the format of JasperReports 7, it
        names a compiled subreport, or the location of a resource is not a constant of the template

        @note With no output path, no report is generated, and the template is not read; an error reading the template
        location is raised here
    */
    commit() {
        if (!generator) {
            return;
        }
        on_exit {
            delete generator;
            releaseAllKept();
        }
        if (outputPath) {
            binary data = generateReport();
            OutputStreamWrapper os = FileLocationHandler::getOutputStreamForLocation(outputPath);
            on_exit {
                os.close();
                os.waitForIo();
            }
            os.write(data);
        }
    }

    #! Completes the create operations: generates the report and writes it to \c output_path, if set
    /** @return the generated report, its format, and the number of data rows in it, if there is no output path;
        otherwise no value is returned
    */
    private *hash<auto> finishCreateImpl() {
        if (outputPath) {
            commit();
            return;
        }
        # the report must be generated before commit() releases the generator
        on_exit commit();
        return {
            "data": getData(),
            "format": outputFormat,
            "record_count": created,
        };
    }

    #! Returns the generated report as binary data
    /** @return the report contents as binary data in the configured output format

        @note This is an alternative to using output_path - get the data directly

        @throw JASPERREPORTS-GENERATE-ERROR generator has already been committed
        @throw JASPERREPORTS-TEMPLATE-ERROR the template is not JRXML source in the format of JasperReports 7, it
        names a compiled subreport, or the location of a resource is not a constant of the template

        @note An error reading the template location is raised here
    */
    auto getData() {
        if (!generator) {
            throw "JASPERREPORTS-GENERATE-ERROR", "generator has already been committed";
        }
        return generateReport();
    }

    #! Returns the number of records created
    int getCreatedCount() {
        return created;
    }

    #! Returns the description of the record type, if any
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return {};
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
} # JasperReportsDataProvider namespace
