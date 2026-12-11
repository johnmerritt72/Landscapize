/**
 * Landscapize Selected Events
 *
 * For each selected video event (or every video event, if none are selected):
 *   1. Widens the event's Pan/Crop box to the project's aspect ratio around the
 *      clip (keeping it centred, full height). The clip looks the same, but the
 *      event now covers the whole frame, with transparent sides.
 *   2. Adds the Landscapize effect after Pan/Crop, if the event doesn't have it yet.
 *
 * Step 1 is needed because VEGAS gives an Event FX only the area the event
 * covers. A default portrait event covers just a narrow strip, which leaves the
 * effect no room to draw the blurred sides.
 *
 * Run it from Tools > Scripting. Undo reverts it in one step.
 **/

using System;
using System.Collections.Generic;
using System.Windows.Forms;
using ScriptPortal.Vegas;

public class EntryPoint
{
    const string PluginUniqueId = "{Svfx:Landscapize.ofx.Landscapize}";
    const string PluginName = "Landscapize";

    public void FromVegas(Vegas vegas)
    {
        PlugInNode plugin = vegas.VideoFX.FindChildByUniqueID(PluginUniqueId);
        if (plugin == null) plugin = vegas.VideoFX.FindChildByName(PluginName);
        if (plugin == null)
        {
            MessageBox.Show("The Landscapize effect was not found in Video FX.\n" +
                            "Install the plugin and restart VEGAS Pro.", "Landscapize");
            return;
        }

        double projectAspect = vegas.Project.Video.PixelAspectRatio *
                               vegas.Project.Video.Width / (double)vegas.Project.Video.Height;

        List<VideoEvent> events = new List<VideoEvent>();
        CollectVideoEvents(vegas, events, true);
        if (events.Count == 0) CollectVideoEvents(vegas, events, false);

        int widened = 0, added = 0;
        using (UndoBlock undo = new UndoBlock("Landscapize"))
        {
            foreach (VideoEvent videoEvent in events)
            {
                Take take = videoEvent.ActiveTake;
                VideoStream stream = take != null ? take.MediaStream as VideoStream : null;
                double mediaPixelAspect = stream != null ? stream.PixelAspectRatio : 1.0;

                bool any = false;
                foreach (VideoMotionKeyframe keyframe in videoEvent.VideoMotion.Keyframes)
                {
                    if (WidenToAspect(keyframe, mediaPixelAspect, projectAspect)) any = true;
                }
                if (any) widened++;

                if (!HasEffect(videoEvent, plugin))
                {
                    Effect fx = videoEvent.Effects.AddEffect(plugin);
                    try { fx.ApplyBeforePanCrop = false; } catch (Exception) { }
                    added++;
                }
            }
        }

        if (events.Count == 0)
            MessageBox.Show("No video events found.", "Landscapize");
    }

    static void CollectVideoEvents(Vegas vegas, List<VideoEvent> events, bool selectedOnly)
    {
        foreach (Track track in vegas.Project.Tracks)
        {
            if (!track.IsVideo()) continue;
            foreach (TrackEvent trackEvent in track.Events)
            {
                VideoEvent videoEvent = trackEvent as VideoEvent;
                if (videoEvent == null) continue;
                if (!selectedOnly || videoEvent.Selected) events.Add(videoEvent);
            }
        }
    }

    static bool HasEffect(VideoEvent videoEvent, PlugInNode plugin)
    {
        foreach (Effect fx in videoEvent.Effects)
        {
            if (fx.PlugIn != null && fx.PlugIn.UniqueID == plugin.UniqueID) return true;
        }
        return false;
    }

    // Widens a Pan/Crop keyframe box (about its centre) until its aspect ratio
    // matches the output. Boxes that are already as wide as the output are left alone.
    static bool WidenToAspect(VideoMotionKeyframe keyframe, double mediaPixelAspect, double outAspect)
    {
        double rotation = keyframe.Rotation;
        keyframe.RotateBy(-rotation);
        bool changed = false;
        try
        {
            double width = Math.Abs(keyframe.TopRight.X - keyframe.TopLeft.X);
            double height = Math.Abs(keyframe.BottomLeft.Y - keyframe.TopLeft.Y);
            if (width > 0 && height > 0)
            {
                double currentAspect = mediaPixelAspect * width / height;
                if (currentAspect < outAspect * 0.999)
                {
                    double factor = outAspect / currentAspect;
                    double cx = keyframe.Center.X;
                    VideoMotionBounds b = new VideoMotionBounds(keyframe.TopLeft, keyframe.TopRight,
                                                                keyframe.BottomRight, keyframe.BottomLeft);
                    b.TopLeft.X = (float)((b.TopLeft.X - cx) * factor + cx);
                    b.TopRight.X = (float)((b.TopRight.X - cx) * factor + cx);
                    b.BottomLeft.X = (float)((b.BottomLeft.X - cx) * factor + cx);
                    b.BottomRight.X = (float)((b.BottomRight.X - cx) * factor + cx);
                    keyframe.Bounds = b;
                    changed = true;
                }
            }
        }
        finally
        {
            keyframe.RotateBy(rotation);
        }
        return changed;
    }
}
