# the Go remote-access library (libs/solar-remote.aar) is called through JNI by name
-keep class go.** { *; }
-keep class org.pvsc.solar.tunnel.** { *; }
# widgets: Glance runs the refresh button callback and WorkManager the worker by class name
-keep class org.pvsc.solar.widget.** { *; }
