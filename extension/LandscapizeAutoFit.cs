// LandscapizeAutoFit.cs
// VEGAS Pro application extension that works with the Landscapize OFX plugin.
//
// VEGAS gives an Event FX only the area the event covers. A portrait clip
// with default Pan/Crop covers just a narrow strip of a landscape frame, so
// Landscapize would have no room to draw its blurred sides. This extension
// watches the project, and whenever a video event has the Landscapize effect
// but its Pan/Crop box is narrower than the frame, it widens the box to the
// project's aspect ratio around the clip. The picture doesn't move, but the
// event now covers the whole frame.
//
// * Each automatic fit is one undo step ("Landscapize: fit Pan/Crop").
// * Events already handled are remembered for the session, so undoing a fit
//   isn't immediately redone. Removing the effect clears that memory.
// * It does nothing during playback or rendering.
// * Tools > Extensions > "Landscapize: Auto-fit Pan/Crop" turns it on or off
//   (the setting is remembered).
//
// Log: %TEMP%\Landscapize_ext_log.txt

using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Windows.Forms;
using ScriptPortal.Vegas;

namespace Landscapize.VegasExtension
{
    public class LandscapizeAutoFit : ICustomCommandModule
    {
        const string PluginUniqueId = "{Svfx:Landscapize.ofx.Landscapize}";
        const string PluginName = "Landscapize";
        const int TickMs = 500;
        const int FullScanEveryTicks = 4;  // periodic safety scan every 2 s

        Vegas vegas;
        CustomCommand command;
        Timer timer;
        PlugInNode plugin;

        bool enabled = true;
        bool dirty = true;
        bool rendering, playing, busy;
        bool appActive = true;
        int ticksSinceScan;
        readonly HashSet<string> handled = new HashSet<string>();

        // ------------------------------------------------------------------

        public void InitializeModule(Vegas v)
        {
            vegas = v;
            enabled = LoadEnabled();
            Log("Landscapize extension loaded in " + SafeVersion() + "; auto-fit " + (enabled ? "on" : "off"));

            command = new CustomCommand(CommandCategory.Tools, "LandscapizeAutoFit");
            command.DisplayName = "Landscapize: Auto-fit Pan/Crop";
            command.Invoked += delegate
            {
                enabled = !enabled;
                SaveEnabled(enabled);
                dirty = true;
                Log("auto-fit " + (enabled ? "on" : "off"));
            };
            command.MenuPopup += delegate { command.Checked = enabled; };

            // Change notifications (some only exist in newer VEGAS versions).
            Subscribe("TrackEventStateChanged", delegate { MarkDirty("TrackEventStateChanged"); });
            Subscribe("TrackEventCountChanged", delegate { MarkDirty("TrackEventCountChanged"); });
            Subscribe("TrackEventDataChanged", delegate { MarkDirty("TrackEventDataChanged"); });
            Subscribe("TrackCountChanged", delegate { MarkDirty("TrackCountChanged"); });
            Subscribe("ProjectOpened", delegate { handled.Clear(); plugin = null; MarkDirty("ProjectOpened"); });
            Subscribe("ProjectClosed", delegate { handled.Clear(); });
            Subscribe("RenderStarted", delegate { rendering = true; });
            Subscribe("RenderFinished", delegate { rendering = false; dirty = true; });
            Subscribe("PlaybackStarted", delegate { playing = true; });
            Subscribe("PlaybackStopped", delegate { playing = false; dirty = true; });
            Subscribe("AppActivated", delegate { appActive = true; dirty = true; });
            Subscribe("AppDeactivate", delegate { appActive = false; });

            timer = new Timer();
            timer.Interval = TickMs;
            timer.Tick += OnTick;
            timer.Start();
        }

        public ICollection GetCustomCommands()
        {
            return new CustomCommand[] { command };
        }

        // ------------------------------------------------------------------

        void Subscribe(string eventName, EventHandler handler)
        {
            try
            {
                EventInfo ev = typeof(Vegas).GetEvent(eventName);
                if (ev == null)
                {
                    Log("(event " + eventName + " not available in this version)");
                    return;
                }
                Delegate d = Delegate.CreateDelegate(ev.EventHandlerType, handler.Target, handler.Method);
                ev.AddEventHandler(vegas, d);
            }
            catch (Exception e)
            {
                Log("subscribe " + eventName + " failed: " + e.Message);
            }
        }

        readonly Dictionary<string, int> notifyCounts = new Dictionary<string, int>();

        void MarkDirty(string source)
        {
            dirty = true;
            int n;
            notifyCounts.TryGetValue(source, out n);
            notifyCounts[source] = n + 1;
            if (n < 5) Log("notification: " + source);
        }

        void OnTick(object sender, EventArgs e)
        {
            if (!enabled || rendering || playing || busy) return;
            ticksSinceScan++;
            bool periodic = appActive && ticksSinceScan >= FullScanEveryTicks;
            if (!dirty && !periodic) return;

            bool wasDirty = dirty;
            dirty = false;
            ticksSinceScan = 0;
            busy = true;
            try
            {
                Scan(wasDirty ? "change" : "periodic");
            }
            catch (Exception ex)
            {
                Log("scan error: " + ex);
            }
            finally
            {
                busy = false;
            }
        }

        // ------------------------------------------------------------------

        PlugInNode FindPlugin()
        {
            if (plugin != null) return plugin;
            plugin = vegas.VideoFX.FindChildByUniqueID(PluginUniqueId);
            if (plugin == null) plugin = vegas.VideoFX.FindChildByName(PluginName);
            return plugin;
        }

        void Scan(string reason)
        {
            Project project = vegas.Project;
            if (project == null) return;
            PlugInNode fx = FindPlugin();
            if (fx == null) return;

            double projectAspect = project.Video.PixelAspectRatio * project.Video.Width / (double)project.Video.Height;

            List<VideoEvent> toFit = new List<VideoEvent>();
            List<string> toFitKeys = new List<string>();
            HashSet<string> withEffect = new HashSet<string>();

            foreach (Track track in project.Tracks)
            {
                if (!track.IsVideo()) continue;
                foreach (TrackEvent trackEvent in track.Events)
                {
                    VideoEvent videoEvent = trackEvent as VideoEvent;
                    if (videoEvent == null || !HasEffect(videoEvent, fx)) continue;

                    string key = Key(track, videoEvent);
                    withEffect.Add(key);
                    if (handled.Contains(key)) continue;

                    if (IsNarrow(videoEvent, projectAspect))
                    {
                        toFit.Add(videoEvent);
                        toFitKeys.Add(key);
                    }
                    else
                    {
                        handled.Add(key);  // already fills the frame
                    }
                }
            }

            // Forget events that no longer carry the effect.
            handled.RemoveWhere(k => !withEffect.Contains(k));

            if (toFit.Count == 0) return;
            using (UndoBlock undo = new UndoBlock("Landscapize: fit Pan/Crop"))
            {
                for (int i = 0; i < toFit.Count; i++)
                {
                    Widen(toFit[i], projectAspect);
                    handled.Add(toFitKeys[i]);
                    Log("fitted Pan/Crop (" + reason + "): " + toFitKeys[i]);
                }
            }
        }

        static string Key(Track track, VideoEvent videoEvent)
        {
            return track.Index + "|" + videoEvent.Start.Nanos + "|" + videoEvent.Length.Nanos;
        }

        static bool HasEffect(VideoEvent videoEvent, PlugInNode fx)
        {
            foreach (Effect effect in videoEvent.Effects)
            {
                PlugInNode p = effect.PlugIn;
                if (p != null && p.UniqueID == fx.UniqueID) return true;
            }
            return false;
        }

        static double MediaPixelAspect(VideoEvent videoEvent)
        {
            Take take = videoEvent.ActiveTake;
            VideoStream stream = take != null ? take.MediaStream as VideoStream : null;
            return stream != null ? stream.PixelAspectRatio : 1.0;
        }

        static double Dist(VideoMotionVertex a, VideoMotionVertex b)
        {
            double dx = a.X - b.X, dy = a.Y - b.Y;
            return Math.Sqrt(dx * dx + dy * dy);
        }

        // True if any Pan/Crop keyframe box is narrower than the output aspect.
        // (Read-only: side lengths are rotation-independent.)
        static bool IsNarrow(VideoEvent videoEvent, double outAspect)
        {
            double par = MediaPixelAspect(videoEvent);
            foreach (VideoMotionKeyframe k in videoEvent.VideoMotion.Keyframes)
            {
                double w = Dist(k.TopLeft, k.TopRight), h = Dist(k.TopLeft, k.BottomLeft);
                if (w > 0 && h > 0 && par * w / h < outAspect * 0.999) return true;
            }
            return false;
        }

        // Widens every narrow keyframe box about its centre to the output aspect.
        static void Widen(VideoEvent videoEvent, double outAspect)
        {
            double par = MediaPixelAspect(videoEvent);
            foreach (VideoMotionKeyframe keyframe in videoEvent.VideoMotion.Keyframes)
            {
                double rotation = keyframe.Rotation;
                keyframe.RotateBy(-rotation);
                try
                {
                    double width = Math.Abs(keyframe.TopRight.X - keyframe.TopLeft.X);
                    double height = Math.Abs(keyframe.BottomLeft.Y - keyframe.TopLeft.Y);
                    if (width <= 0 || height <= 0) continue;
                    double current = par * width / height;
                    if (current >= outAspect * 0.999) continue;

                    double factor = outAspect / current;
                    double cx = keyframe.Center.X;
                    VideoMotionBounds b = new VideoMotionBounds(keyframe.TopLeft, keyframe.TopRight,
                                                                keyframe.BottomRight, keyframe.BottomLeft);
                    b.TopLeft.X = (float)((b.TopLeft.X - cx) * factor + cx);
                    b.TopRight.X = (float)((b.TopRight.X - cx) * factor + cx);
                    b.BottomLeft.X = (float)((b.BottomLeft.X - cx) * factor + cx);
                    b.BottomRight.X = (float)((b.BottomRight.X - cx) * factor + cx);
                    keyframe.Bounds = b;
                }
                finally
                {
                    keyframe.RotateBy(rotation);
                }
            }
        }

        // ------------------------------------------------------------------
        // Settings and log

        static string SettingsPath
        {
            get
            {
                return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
                                    "Landscapize", "autofit.txt");
            }
        }

        static bool LoadEnabled()
        {
            try
            {
                return !File.Exists(SettingsPath) || File.ReadAllText(SettingsPath).Trim() != "off";
            }
            catch (Exception)
            {
                return true;
            }
        }

        static void SaveEnabled(bool on)
        {
            try
            {
                Directory.CreateDirectory(Path.GetDirectoryName(SettingsPath));
                File.WriteAllText(SettingsPath, on ? "on" : "off");
            }
            catch (Exception)
            {
            }
        }

        string SafeVersion()
        {
            try { return vegas.Version; } catch (Exception) { return "VEGAS"; }
        }

        static int logLines;
        const int MaxLogLines = 500;

        static void Log(string message)
        {
            try
            {
                if (logLines >= MaxLogLines) return;
                string path = Path.Combine(Path.GetTempPath(), "Landscapize_ext_log.txt");
                string line = DateTime.Now.ToString("HH:mm:ss.fff") + "  " + message + Environment.NewLine;
                if (logLines == 0) File.WriteAllText(path, line);
                else File.AppendAllText(path, line);
                logLines++;
            }
            catch (Exception)
            {
            }
        }
    }
}
