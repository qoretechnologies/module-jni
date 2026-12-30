# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MqttDataProvider module definition

/** MqttDataProvider.qc Copyright 2022 - 2026 Qore Technologies, s.r.o.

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

%module-cmd(jni) import org.eclipse.paho.mqttv5.client.MqttClient
%module-cmd(jni) import org.eclipse.paho.mqttv5.client.MqttConnectionOptions
%module-cmd(jni) import org.eclipse.paho.mqttv5.client.persist.MemoryPersistence
%module-cmd(jni) import org.eclipse.paho.mqttv5.client.IMqttMessageListener
%module-cmd(jni) import org.eclipse.paho.mqttv5.client.MqttDisconnectResponse
%module-cmd(jni) import org.eclipse.paho.mqttv5.common.MqttMessage
%module-cmd(jni) import org.eclipse.paho.mqttv5.common.MqttException
%module-cmd(jni) import org.eclipse.paho.mqttv5.common.packet.MqttProperties
%module-cmd(jni) import org.eclipse.paho.mqttv5.common.packet.UserProperty
%module-cmd(jni) import org.eclipse.paho.mqttv5.client.MqttCallback
%module-cmd(jni) import org.eclipse.paho.mqttv5.client.IMqttToken
%module-cmd(jni) import java.util.ArrayList
%module-cmd(jni) import java.util.Properties
%module-cmd(jni) import java.lang.Runnable
%module-cmd(jni) import java.lang.ref.WeakReference
%module-cmd(jni) import java.util.concurrent.ScheduledThreadPoolExecutor
%module-cmd(jni) import java.util.concurrent.TimeUnit

%try-module json >= 1.5
%define NoJson
%endtry

%try-module yaml
%define NoYaml
%endtry

#! contains all public definitions in the MqttDataProvider module
public namespace MqttDataProvider {
#! Event- and message-based data provider for MQTT client-side events
/** Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the MQTT client and the connection
    options of AbstractMqttDataProvider; the members that hold them are \c transient (qore#7944).

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_FILESYSTEM) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
*/
public class MqttDataProvider inherits AbstractFunctionalMqttDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "mqtt",
            "desc": "Parent data provider for MQTT messaging functionality",
            "supports_children": True,
        } + AbstractFunctionalMqttDataProvider::ProviderInfo - "supports_children";

        #! Child data provider map
        const ChildMap = {
            "devices": Class::forName("MqttDevicesDataProvider"),
        };
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : AbstractFunctionalMqttDataProvider(options) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(MqttDataProvider::AppName);
    }

    #! Creates the object from a connection with the options of its creator (qore#7811)
    constructor(MqttConnection conn, *hash<auto> options) : AbstractFunctionalMqttDataProvider(conn, options) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(MqttDataProvider::AppName);
    }

    string getName() {
        return "mqtt";
    }

    #! Returns data provider static info
    hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Return data provider summary info
    *list<hash<DataProvider::DataProviderSummaryInfo>> getChildProviderSummaryInfo() {
        return map $1.getConstant("ProviderSummaryInfo").getValue(), ChildMap.iterator();
    }

    #! Returns a list of child data provider names, if any
    /** @return a list of child data provider names, if any
    */
    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown

        @see getChildProviderEx()
    */
    private *DataProvider::AbstractDataProvider getChildProviderImpl(string name) {
        if (*Class cls = ChildMap{name}) {
            return cls.newObject(self);
        }
    }
}
}
