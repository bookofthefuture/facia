import sqlite3, os, subprocess, json, sys
T = sys.argv[1]
db = sqlite3.connect(T + "/files.db")
db.execute("CREATE TABLE DETAILS (ID INTEGER PRIMARY KEY AUTOINCREMENT, PATH TEXT, SIZE INTEGER, TIMESTAMP INTEGER, TITLE TEXT, DURATION TEXT, BITRATE INTEGER, SAMPLERATE INTEGER, CREATOR TEXT, ARTIST TEXT, ALBUM TEXT, GENRE TEXT, COMMENT TEXT, CHANNELS INTEGER, DISC INTEGER, TRACK INTEGER, DATE DATE, RESOLUTION TEXT, THUMBNAIL BOOL, ALBUM_ART INTEGER, ROTATION INTEGER, DLNA_PN TEXT, MIME TEXT)")
db.execute("CREATE TABLE ALBUM_ART (ID INTEGER PRIMARY KEY AUTOINCREMENT, PATH TEXT NOT NULL)")
db.execute("INSERT INTO ALBUM_ART (PATH) VALUES (?)", (T + "/lib/Test Artist/First Album/cover.jpg",))
for root, _, files in os.walk(T + "/lib"):
    for f in files:
        p = os.path.join(root, f)
        if f.lower().endswith((".jpg", ".jpeg", ".png")): continue
        j = json.loads(subprocess.check_output(["ffprobe","-v","quiet","-print_format","json","-show_format",p]))
        tags = {k.lower(): v for k, v in j["format"].get("tags", {}).items()}
        d = float(j["format"]["duration"]); dur = "%d:%02d:%06.3f" % (d // 3600, d % 3600 // 60, d % 60)
        art = 1 if "First Album" in p else 0
        db.execute("INSERT INTO DETAILS (PATH,TITLE,DURATION,ARTIST,ALBUM,TRACK,DISC,ALBUM_ART,MIME) VALUES (?,?,?,?,?,?,?,?,?)",
            (p, tags.get("title"), dur, tags.get("artist"), tags.get("album"), int(tags.get("track", "0").split("/")[0] or 0), 0, art, "audio/x-flac"))
db.execute("INSERT INTO DETAILS (PATH,TITLE,MIME) VALUES (?,?,?)", (T + "/lib/cover-video.mp4", "not audio", "video/mp4"))
db.commit()
print(db.execute("select count(*) from DETAILS").fetchone())
