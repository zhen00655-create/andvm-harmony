# HarmoSail website

The public site is generated with Python 3. English is the default. The language link keeps the reader on the corresponding page. Build into an empty directory and serve it locally.

```sh
python3 scripts/build-website.py .work/site-preview
python3 -m http.server --bind 127.0.0.1 --directory .work/site-preview
```

The Pages workflow uploads the generated HTML, CSS, JavaScript, sitemap and public assets. Edit shared feature and milestone descriptions in `website/content.py`.

Both `privacy.html` and `zh/privacy.html` render the same Chinese policy shipped in `entry/src/main/resources/rawfile/privacy-policy.json`. Edit that source to keep the offline app and public policy consistent. Policy changes also trigger the Pages workflow on main. Deployment is required before using the public URL in store metadata.

## Device artwork

The gallery includes the GPU Linux desktop and floating Files window on the unfolded display, plus the terminal, session switcher, appearance settings and desktop home on the cover display.

Keep original screenshots local. Review the application area for personal files and tokens, crop the top 104 pixels containing system status and notifications, then export RGB JPEGs without source metadata. `design/frame.py` adds a consistent status strip and a frame using the separate screen dimensions and camera positions. Only reviewed exports belong in `assets/`.

```sh
python3 website/design/frame.py inner website/assets/pura-inner-desktop.jpg website/assets/pura-inner-desktop-phone.png
python3 website/design/frame.py cover website/assets/pura-cover-terminal.jpg website/assets/pura-cover-terminal-phone.png
```

The public pages describe the current development branch explicitly. Keep build and source links aligned with that branch until its implementation is promoted to the default branch. Historical changelog entries describe their respective builds.
