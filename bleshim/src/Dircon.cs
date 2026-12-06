// The game's Wahoo Direct Connect path -- a KICKR on Wi-Fi or Ethernet rather
// than Bluetooth -- with Avahi doing the browsing Apple Bonjour does on Windows.
//
// What the game does, read out of WindowsConnectivity.dll's IL
// (WahooDirconManager.WahooProgram, one instance in the static
// FunctionsManager.MyWhoosh::dirconManager):
//
//     WFTNP_StartScan      Bonjour Browse("_wahoo-fitness-tnp._tcp.")
//     ServiceFound         services[serviceName] = new ResolveData{...}; Resolve(...)
//     ServiceResolved      read "mac-address" and "serial-number" from the TXT
//                          record, then either
//                            - auto-connect: a saved power device whose serial
//                              matches -> new DirconSensor(...).Connect(), or
//                            - scannedList[hostName] = "serial:x:name:x:domain:x:
//                              type:x:host:x:port", which GetAllScannedDevices
//                              turns into the rows of the pairing screen (and a
//                              paired, disconnected sensor on that host is told
//                              to reconnect).
//
// Everything after that is the game's own managed code: DirconSensor resolves
// the host name with System.Net.Dns and talks to the trainer over a TcpClient,
// both of which work under wine-mono.  The browse and resolve are what do not:
// they are Bonjour COM objects behind the Bonjour gate (../ENGINEERING.md), so
// with the gate shut isBonjourEnabled is false, WFTNP_StartScan returns at its
// first branch, and nothing ever reaches ServiceFound.
//
// So this is the missing browser.  It never opens the gate -- isBonjourEnabled
// stays false, and every Bonjour path in the game stays shut.  Instead:
//
//   * every CheckMs it looks at the game's own state and asks whether the
//     game would be browsing right now (GameWouldBrowse), and keeps the
//     helper's Avahi browse in step with that;
//   * each instance the helper resolves is handed to the game the way
//     Bonjour would: a ResolveData in `services`, as ServiceFound adds, then
//     what ServiceResolved does with it once it has the two TXT keys
//     (Resolved below, step by step against the IL).
//
// Calling the game's own ServiceResolved would be better, and does not work
// under mono.  Its first and last parameters are Bonjour's DNSSDService and
// TXTRecord, which it dereferences, and they are embedded interop interfaces
// whose metadata carries vtable-gap placeholders (_VtblGap1_4 stands for four
// slots).  mono refuses any managed class implementing one -- measured in the
// prefix: "TypeLoadException: Type X has invalid vtable method slot 5", and a
// native crash for the same class emitted at run time.  So the part after the
// TXT record is read is done here, on the game's own fields and with its own
// DirconSensor and SendConnectCallback; only the Bonjour plumbing is ours.
//
// A name is handed over once per scan.  ServiceResolved needs it in
// `services` to do anything, StartScanningAll clears `services` when a new
// scan starts, and Bonjour resolves each instance once per browse; so "not in
// `services`" is exactly "Bonjour would deliver this now".
//
// Reflection, not a reference, for the game's types: this assembly is built
// without WindowsConnectivity.dll, and is loaded into processes that have none
// (TestBle.exe), where everything here is a logged no-op.

using System;
using System.Collections;
using System.Collections.Generic;
using System.Net;
using System.Reflection;
using System.Text;
using System.Threading;

namespace MyWhoosh.Ble
{
    public static class Dircon
    {
        public const string ServiceType = "_wahoo-fitness-tnp._tcp";

        // What the game's ServiceFound and ServiceResolved are given by
        // Bonjour, which they compare and store verbatim.
        const string RegType = "_wahoo-fitness-tnp._tcp.";
        const string Domain = "local.";

        const string GameAssembly = "WindowsConnectivity";
        const string FunctionsType = "FunctionsManager.MyWhoosh";
        const string ManagerField = "dirconManager";
        const string ResolveDataType = "WahooDirconManager.ResolveData";
        const string SensorType = "WahooDirconDevice.DirconSensor";

        // EDeviceTypeEnum 1 is the power device -- the trainer -- and
        // hardwareProtocolType 3 is DIRCON: the pair OnPairWidgetOpen checks
        // before it browses to auto-connect.
        const int PowerDevice = 1;
        const int DirconProtocol = 3;

        const int CheckMs = 2000;
        static readonly TimeSpan RefusedRetry = TimeSpan.FromSeconds(30);
        // How long a host name may take to resolve inside Wine before the
        // address is handed over instead (HostFor).
        const int ResolveTimeoutMs = 3000;

        const BindingFlags AnyInstance = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;
        const BindingFlags AnyStatic = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static;

        static readonly object Gate = new object();
        static Timer checker;
        static int busy;                    // a Tick is running: Interlocked, not a lock
        static bool subscribed;
        static int browsingOn = -1;         // Backend.Generation of our browse, -1 none
        static DateTime nextTry;
        static bool saidManager;
        // What the helper has resolved and not lost, by instance name.  Only
        // while we browse: the helper forgets its own copy when told to stop,
        // and announces everything again on the next browse.
        static readonly Dictionary<string, BackendEvent> Found = new Dictionary<string, BackendEvent>();
        // Host name -> what to hand the game for it (HostFor); a lookup that
        // timed out once is not repeated on every scan.
        static readonly Dictionary<string, string> HostChoice = new Dictionary<string, string>();
        // Names already logged as unusable, so one is not logged every scan.
        static readonly Dictionary<string, bool> SaidUnusable = new Dictionary<string, bool>();

        /// Start watching the game's DIRCON state.  Called once from Loader,
        /// inside the game.  Never throws.
        public static void Start()
        {
            try
            {
                lock (Gate)
                {
                    if (checker != null) return;
                    if (!subscribed) { subscribed = true; Backend.Received += OnEvent; }
                    checker = new Timer(_ => Tick(), null, CheckMs, CheckMs);
                }
            }
            catch (Exception e) { Backend.Log("Dircon: not started: " + e.Message); }
        }

        static void Kick()
        {
            lock (Gate) if (checker != null) checker.Change(0, CheckMs);
        }

        /// One round: browse if and only if the game would, and hand over
        /// whatever it has not been told about yet.  Timer threads; one at a
        /// time, a tick arriving meanwhile is simply skipped (the next one is
        /// CheckMs away, and an event Kicks one anyway).
        static void Tick()
        {
            if (Interlocked.CompareExchange(ref busy, 1, 0) != 0) return;
            try
            {
                object mgr = Manager();
                bool want = mgr != null && GameWouldBrowse(mgr);
                if (!Browse(want) || !want) return;

                List<BackendEvent> found;
                lock (Gate) found = new List<BackendEvent>(Found.Values);
                foreach (BackendEvent ev in found)
                    Deliver(mgr, ev);
            }
            catch (Exception e) { Backend.Log("Dircon: " + e.GetType().Name + ": " + e.Message); }
            finally { Interlocked.Exchange(ref busy, 0); }
        }

        /// Whether the game, with Bonjour, would have a browse running now.
        /// It starts one from StartScan (the pairing screen's scan, which sets
        /// scanDeviceType; StopScan zeroes it) and from OnPairWidgetOpen when
        /// a saved DIRCON trainer is to be auto-connected (StopScanningAll
        /// clears autoConnect).  Nothing is browsed for a player with no
        /// network trainer, outside the pairing screen.
        static bool GameWouldBrowse(object mgr)
        {
            Type t = mgr.GetType();
            if (Flag(t, mgr, "isApplicationQuitRequested")) return false;
            if (Convert.ToInt32(Get(t, mgr, "scanDeviceType")) != 0) return true;
            if (!Flag(t, mgr, "isWidgetInitialized") || !Flag(t, mgr, "autoConnect")
                || !Flag(t, mgr, "autoConnectPower"))
                return false;

            object power = SavedPower(t, mgr);
            if (power == null) return false;
            return Convert.ToInt32(Get(power.GetType(), power, "hardwareProtocolType")) == DirconProtocol;
        }

        /// Make the helper's browse match `want`; true when it is browsing.
        static bool Browse(bool want)
        {
            int gen;
            lock (Gate)
            {
                if (!want && browsingOn < 0) return false;  // idle: not even a helper check
                if (want && DateTime.UtcNow < nextTry) return false;
            }
            if (!Backend.Available) return false;
            gen = Backend.Generation;

            if (!want)
            {
                if (browsingOn == gen)
                    Backend.Call("op", "browse", "type", ServiceType, "enable", false);
                lock (Gate) { browsingOn = -1; Found.Clear(); }
                Backend.Log("Dircon: the game stopped looking for network trainers");
                return false;
            }
            if (browsingOn == gen) return true;

            // A browse on an earlier connection died with it; what it found
            // is announced again by the new one.
            lock (Gate) Found.Clear();
            if (Backend.Call("op", "browse", "type", ServiceType, "enable", true) != null)
            {
                lock (Gate) browsingOn = gen;
                Backend.Log("Dircon: looking for network trainers (" + ServiceType + ")");
                return true;
            }
            Backend.Log("Dircon: the helper cannot browse for " + ServiceType
                        + " -- is avahi-daemon running?  Asking again in "
                        + (int)RefusedRetry.TotalSeconds + " s");
            lock (Gate) nextTry = DateTime.UtcNow + RefusedRetry;
            return false;
        }

        static void OnEvent(BackendEvent ev)
        {
            if (ev.ServiceType == null || ev.ServiceType.TrimEnd('.') != ServiceType) return;
            string name = ev.Name ?? "";
            if (ev.Kind == "service_lost")
            {
                // Nothing to tell the game: Bonjour's ServiceLost only drops
                // a `services` key (one it spells differently and so never
                // finds), and the sensor's own socket notices a trainer gone.
                lock (Gate) Found.Remove(name);
                Backend.Log("Dircon: " + name + " went away");
                return;
            }
            if (ev.Kind != "service") return;
            // Not gated on browsingOn: the helper may send what it finds
            // before Browse has seen its reply, and Avahi does not repeat
            // itself.  Found is cleared before each browse and on stop, and
            // nothing in it reaches the game unless the game is looking.
            lock (Gate) Found[name] = ev;
            Kick();
        }

        /// Hand one trainer to the game, as Bonjour's ServiceFound and then
        /// ServiceResolved would.  Never throws.
        static void Deliver(object mgr, BackendEvent ev)
        {
            string name = ev.Name ?? "";
            try
            {
                Type prog = mgr.GetType();
                IDictionary services = Get(prog, mgr, "services") as IDictionary;
                if (services == null) { Backend.Log("Dircon: the game has no services map"); return; }
                if (services.Contains(name)) return;        // told already, this scan
                if (string.IsNullOrEmpty(ev.Ip) || ev.Port <= 0 || ev.Port > 65535)
                {
                    Unusable(name, "resolved without a usable address");
                    return;
                }
                Type rdType = prog.Assembly.GetType(ResolveDataType, false);
                if (rdType == null) { Backend.Log("Dircon: the game has no " + ResolveDataType); return; }

                // ServiceFound: one ResolveData per instance name.
                object rd = Activator.CreateInstance(rdType);
                Set(rdType, rd, "InterfaceIndex", 0u);
                Set(rdType, rd, "ServiceName", name);
                Set(rdType, rd, "RegistrationType", RegType);
                Set(rdType, rd, "Domain", Domain);
                services[name] = rd;

                Resolved(mgr, prog, rd, name, ev);
            }
            catch (Exception e)
            {
                Exception inner = e is TargetInvocationException && e.InnerException != null ? e.InnerException : e;
                Backend.Log("Dircon: handing " + name + " to the game failed: "
                            + inner.GetType().Name + ": " + inner.Message);
            }
        }

        /// WahooProgram::ServiceResolved from IL_0045 on, with its Bonjour
        /// arguments replaced by what Avahi found: fullName by FullName(name),
        /// whose CleanResolvedName is `name`; hostName by HostFor; the
        /// TXTRecord by the helper's "key=value" list.  Labels are the IL's.
        static void Resolved(object mgr, Type prog, object rd, string name, BackendEvent ev)
        {
            string fullName = FullName(name);
            string host = HostFor(ev);

            // IL_004d: the instance must be known, and no sensor still connecting.
            IList tasks = Get(prog, mgr, "sensorTasks") as IList;
            if (tasks != null && tasks.Count > 0)
            {
                Backend.Log("Dircon: found " + name + " while the game is still connecting a sensor;"
                            + " it ignores it, as it would on Windows");
                return;
            }
            SetStatic(prog, "isConnectRequested", 0);                       // IL_0075

            Type rdType = rd.GetType();                                     // IL_0088
            Set(rdType, rd, "InterfaceIndex", 0u);
            Set(rdType, rd, "FullName", fullName);
            Set(rdType, rd, "HostName", host);
            Set(rdType, rd, "Port", ev.Port);

            Dictionary<string, string> txt = ParseTxt(ev.Txt);              // IL_00af..IL_01ba
            string mac, serial;
            if (!txt.TryGetValue("mac-address", out mac) || mac.Length == 0)
            {
                Unusable(name, "advertises no mac-address");
                return;
            }
            if (!txt.TryGetValue("serial-number", out serial) || serial.Length == 0)
            {
                Unusable(name, "advertises no serial-number");
                return;
            }

            // IL_01bb: a saved power device to auto-connect, and this is it.
            if (Flag(prog, mgr, "autoConnect") && Flag(prog, mgr, "autoConnectPower"))
            {
                object saved = SavedPower(prog, mgr);
                if (saved != null)
                {
                    string[] parts = ((string)Get(saved.GetType(), saved, "deviceUuid") ?? "")
                        .Split(new[] { ":x:" }, StringSplitOptions.None);
                    if (parts.Length >= 6 && ulong.Parse(parts[0]) == ulong.Parse(serial))
                    {
                        AutoConnect(mgr, prog, saved, parts, serial, fullName, name);
                        return;
                    }
                }
            }

            // IL_02d1: EScanMechanism 0 is the only one the game ever uses
            // (nothing assigns the field); the other connects to every trainer
            // found, and is not something to start doing on the game's behalf.
            if (Convert.ToInt32(Get(prog, mgr, "scanMechanism")) != 0)
            {
                Backend.Log("Dircon: the game uses a scan mechanism this does not know; " + name + " not handed over");
                return;
            }
            IDictionary scanned = (IDictionary)Get(prog, mgr, "scannedList");
            scanned[host] = string.Format("{0}:x:{1}:x:{2}:x:{3}:x:{4}:x:{5}",
                                          serial, name, Domain, RegType, host, ev.Port);
            Backend.Log("Dircon: " + name + " at " + ev.Ip + ":" + ev.Port + " (" + host
                        + ", serial " + serial + ") is in the game's list");

            // IL_0333: the paired trainer on this host, gone quiet: wake it.
            IDictionary paired = Get(prog, mgr, "pairedList") as IDictionary;
            object sensor = paired == null ? null : Lookup(paired, PowerDevice);
            if (sensor == null) return;
            Type st = sensor.GetType();
            if (Flag(st, sensor, "isConnected")) return;
            if (!(bool)st.GetMethod("IsPaired", AnyInstance, null, Type.EmptyTypes, null).Invoke(sensor, null)) return;
            string sensorHost = Get(st, sensor, "WFTNP_HostName") as string;
            if (sensorHost == null || !sensorHost.Equals(host)) return;
            Backend.Log("Dircon: asking the paired " + name + " to reconnect");
            MethodInfo reconnect = st.GetMethod("TryToReconnect", AnyInstance, null, Type.EmptyTypes, null);
            OffThread("reconnecting " + name, () => reconnect.Invoke(sensor, null));
            SetStatic(prog, "isConnectRequested", 0);
        }

        /// ServiceResolved IL_01f5..IL_02d0: connect the saved trainer.  Its
        /// host and port are the saved ones, as in the game; the new sensor is
        /// recorded in deviceList unless one is there already, the engine is
        /// told, and the sensor connects.
        static void AutoConnect(object mgr, Type prog, object saved, string[] parts,
                                string serial, string fullName, string name)
        {
            Type sensorType = prog.Assembly.GetType(SensorType, false);
            ConstructorInfo ctor = null;
            if (sensorType != null)
                foreach (ConstructorInfo c in sensorType.GetConstructors(AnyInstance))
                    if (c.GetParameters().Length == 7) { ctor = c; break; }
            MethodInfo callback = prog.GetMethod("SendConnectCallback", AnyInstance);
            if (ctor == null || callback == null)
            {
                Backend.Log("Dircon: the game has no " + (ctor == null ? SensorType + "(7 args)" : "SendConnectCallback"));
                return;
            }

            object sensor = ctor.Invoke(new object[]
            {
                mgr, ulong.Parse(serial), fullName, parts[3], parts[1], parts[4], int.Parse(parts[5]),
            });
            IDictionary devices = (IDictionary)Get(prog, mgr, "deviceList");
            ulong key = ulong.Parse(parts[0].Replace(".", ""));
            if (!devices.Contains(key)) devices.Add(key, sensor);

            Backend.Log("Dircon: auto-connecting the saved trainer " + name + " at " + parts[4] + ":" + parts[5]);
            object deviceType = Get(saved.GetType(), saved, "deviceType");
            MethodInfo connect = sensorType.GetMethod("Connect", AnyInstance, null, Type.EmptyTypes, null);
            OffThread("auto-connecting " + name, () =>
            {
                callback.Invoke(mgr, new object[] { deviceType, sensor });
                connect.Invoke(sensor, null);
            });
        }

        /// Run a call into the game's sensor code on a thread of its own.
        /// DirconSensor.Connect starts an async connection whose first await
        /// is the DNS lookup; when that completes at once -- an address rather
        /// than a name -- the socket, the handshake and the read loop all run
        /// on the caller's thread, for as long as the trainer stays connected.
        /// On Windows that thread is Bonjour's; here it must not be the timer
        /// that keeps the browse going.  Measured in the prefix: called
        /// inline, Connect did not return.
        static void OffThread(string what, Action work)
        {
            var t = new Thread(() =>
            {
                try { work(); }
                catch (Exception e)
                {
                    Exception inner = e is TargetInvocationException && e.InnerException != null ? e.InnerException : e;
                    Backend.Log("Dircon: " + what + " failed: " + inner.GetType().Name + ": " + inner.Message);
                }
            });
            t.IsBackground = true;
            t.Name = "Dircon: " + what;
            t.Start();
        }

        // ------------------------------------------------- heart rate

        // EDeviceTypeEnum 4 is a heart-rate device.
        const int HeartDevice = 4;
        const string HeartRateService = "0000180d";
        static string heartNote;            // the last thing HeartRows logged

        /// Rows to add to WD_GetScannedDevicesList: the connected network
        /// trainer, offered as a heart-rate source, when it carries one.
        /// Called by ../../exportshim on every poll of that list.  Never
        /// throws; nothing to add is an empty array.
        ///
        /// A KICKR with a strap paired to its built-in bridge passes the
        /// strap on as the Heart Rate service, and the game's DirconSensor
        /// reads it: it keeps 180D in WFTNP_DiscoverServices, subscribes to
        /// 2A37 and stores each value in SensorBase.Heart.  PairDevice can
        /// pair the paired trainer as heart rate (deviceType 4 under the
        /// pairedList[1] branch), and GetHeart reads it from pairedList[4].
        /// What never happens is the row to pick: GetAllScannedDevices
        /// offers the paired trainer as controllable or cadence, and as heart
        /// only from a cadence pairing during a *cadence* scan.  So during a
        /// heart-rate scan, this builds the row the game builds for the other
        /// two, from the same calls.
        public static object[] HeartRows()
        {
            try { return HeartRowsCore(); }
            catch (Exception e)
            {
                Exception inner = e is TargetInvocationException && e.InnerException != null ? e.InnerException : e;
                HeartNote("Dircon: heart-rate row failed: " + inner.GetType().Name + ": " + inner.Message);
                return new object[0];
            }
        }

        static object[] HeartRowsCore()
        {
            object mgr = Manager();
            if (mgr == null) return new object[0];
            Type prog = mgr.GetType();
            if (Convert.ToInt32(Get(prog, mgr, "scanDeviceType")) != HeartDevice
                || Convert.ToInt32(Get(prog, mgr, "scanMechanism")) != 0
                || Flag(prog, mgr, "isApplicationQuitRequested"))
            {
                heartNote = null;           // next heart scan says its piece again
                return new object[0];
            }

            IDictionary paired = Get(prog, mgr, "pairedList") as IDictionary;
            if (paired == null || Lookup(paired, HeartDevice) != null) return new object[0];
            object sensor = Lookup(paired, PowerDevice);
            if (sensor == null) return new object[0];
            Type st = sensor.GetType();
            if (!Flag(st, sensor, "isConnected") || Convert.ToUInt64(Get(st, sensor, "identifier")) == 0)
                return new object[0];

            string name = Get(st, sensor, "sensorName") as string ?? "the trainer";
            IDictionary services = Get(st, sensor, "WFTNP_Services") as IDictionary;
            bool hasHeart = false;
            var seen = new StringBuilder();
            if (services != null)
                foreach (object k in services.Keys)
                {
                    string s = (k as string ?? "").Replace("-", "").ToLowerInvariant();
                    if (s.StartsWith(HeartRateService, StringComparison.Ordinal)) hasHeart = true;
                    if (seen.Length > 0) seen.Append(", ");
                    seen.Append(k);
                }
            if (!hasHeart)
            {
                HeartNote("Dircon: " + name + " offers no Heart Rate service over Direct Connect"
                          + " (services: " + (seen.Length == 0 ? "none" : seen.ToString()) + ")");
                return new object[0];
            }

            // GetAllScannedDevices IL_0079..IL_009e, with scanDeviceType 4.
            object desc = st.GetMethod("GetSensorDescription", AnyInstance, null, Type.EmptyTypes, null)
                            .Invoke(sensor, null);
            MethodInfo info = desc.GetType().GetMethod("GetDeviceInformation", AnyInstance);
            object devType = Enum.ToObject(info.GetParameters()[0].ParameterType, HeartDevice);
            object row = info.Invoke(desc, new object[] { devType });
            Set(row.GetType(), row, "displayValue", "");
            HeartNote("Dircon: offering " + name + " as a heart-rate source (Heart Rate service over Direct Connect)");
            return new object[] { row };
        }

        static void HeartNote(string msg)
        {
            if (msg == heartNote) return;
            heartNote = msg;
            Backend.Log(msg);
        }

        static object SavedPower(Type prog, object mgr)
        {
            IDictionary saved = Get(prog, mgr, "autoConnectDeviceList") as IDictionary;
            return saved == null ? null : Lookup(saved, PowerDevice);
        }

        /// The value under an enum key, by its number.
        static object Lookup(IDictionary d, int key)
        {
            foreach (DictionaryEntry e in d)
                if (Convert.ToInt32(e.Key) == key) return e.Value;
            return null;
        }

        static void Unusable(string name, string why)
        {
            bool said;
            lock (Gate) { said = SaidUnusable.ContainsKey(name); SaidUnusable[name] = true; }
            if (!said) Backend.Log("Dircon: " + name + " " + why + ", so the game cannot use it");
        }

        /// The host string the game will dial.  DirconSensor resolves it with
        /// System.Net.Dns, which under Wine is the host's own resolver: a
        /// ".local" name resolves only where nss-mdns is installed, and with
        /// several addresses the game keeps only one containing "192.168".  So
        /// the name is handed over when it resolves here to exactly the address
        /// Avahi found -- it survives a DHCP change and is what Windows would
        /// pass -- and the address itself otherwise, which always works.  The
        /// game saves whichever it was given with the pairing.
        static string HostFor(BackendEvent ev)
        {
            string host = (ev.Host ?? "").TrimEnd('.');
            if (host.Length == 0) return ev.Ip;
            string key = host + "|" + ev.Ip;
            lock (Gate)
            {
                string known;
                if (HostChoice.TryGetValue(key, out known)) return known;
            }

            string choice = ev.Ip;
            string why;
            try
            {
                var lookup = Dns.GetHostAddressesAsync(host);
                if (!lookup.Wait(ResolveTimeoutMs))
                    why = "does not resolve inside Wine within " + ResolveTimeoutMs + " ms";
                else if (lookup.Result.Length == 1 && lookup.Result[0].ToString() == ev.Ip)
                    { choice = host; why = null; }
                else
                    why = "resolves inside Wine to " + Join(lookup.Result) + ", not just " + ev.Ip;
            }
            catch (Exception e)
            {
                Exception inner = e is AggregateException && e.InnerException != null ? e.InnerException : e;
                why = "does not resolve inside Wine (" + inner.Message + ")";
            }
            if (why != null)
                Backend.Log("Dircon: " + host + " " + why + "; handing the game " + ev.Ip
                            + " instead (install nss-mdns to keep the name)");
            lock (Gate) HostChoice[key] = choice;
            return choice;
        }

        static string Join(IPAddress[] addrs)
        {
            var sb = new StringBuilder();
            foreach (IPAddress a in addrs) { if (sb.Length > 0) sb.Append(", "); sb.Append(a); }
            return sb.Length == 0 ? "nothing" : sb.ToString();
        }

        /// Bonjour's full name for an instance: the instance label escaped the
        /// DNS-SD way, then the type and the domain.  The game's
        /// CleanResolvedName strips the suffix and decodes \DDD back to the
        /// instance name, which it looks up in `services`; escaping every
        /// character it would have to decode keeps that round trip exact.
        static string FullName(string name)
        {
            var sb = new StringBuilder();
            foreach (char c in name)
            {
                if (c == ' ' || c == '.' || c == '\\' || c < 0x20)
                    sb.Append('\\').Append(((int)c).ToString("D3"));
                else
                    sb.Append(c);
            }
            return sb.Append('.').Append(RegType).Append(Domain).ToString();
        }

        static Dictionary<string, string> ParseTxt(List<string> entries)
        {
            var txt = new Dictionary<string, string>();
            if (entries == null) return txt;
            foreach (string e in entries)
            {
                if (string.IsNullOrEmpty(e)) continue;
                int eq = e.IndexOf('=');
                string k = eq < 0 ? e : e.Substring(0, eq);
                if (!txt.ContainsKey(k)) txt[k] = eq < 0 ? "" : e.Substring(eq + 1);
            }
            return txt;
        }

        // ----------------------------------------------------------- game

        static object Manager()
        {
            Type f = FindGameType(FunctionsType);
            if (f == null) return null;
            FieldInfo fi = f.GetField(ManagerField, AnyStatic);
            if (fi == null)
            {
                if (!saidManager) { saidManager = true; Backend.Log("Dircon: no " + FunctionsType + "::" + ManagerField); }
                return null;
            }
            return fi.GetValue(null);
        }

        static object Get(Type t, object o, string field)
        {
            return Field(t, field).GetValue(o);
        }

        /// A field of the type or of a base class: SensorBase.isConnected is
        /// read through a DirconSensor.
        static FieldInfo Field(Type t, string field)
        {
            for (Type b = t; b != null; b = b.BaseType)
            {
                FieldInfo f = b.GetField(field, AnyInstance | BindingFlags.DeclaredOnly);
                if (f != null) return f;
            }
            throw new MissingFieldException(t.FullName, field);
        }

        static void SetStatic(Type t, string field, object value)
        {
            FieldInfo f = t.GetField(field, AnyStatic);
            if (f == null) throw new MissingFieldException(t.FullName, field);
            f.SetValue(null, value);
        }

        static bool Flag(Type t, object o, string field) { return (bool)Get(t, o, field); }

        static void Set(Type t, object o, string field, object value)
        {
            Field(t, field).SetValue(o, value);
        }

        static Type FindGameType(string name)
        {
            foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
            {
                if (a.GetName().Name != GameAssembly) continue;
                Type t = a.GetType(name, false);
                if (t != null) return t;
            }
            return null;
        }
    }
}
