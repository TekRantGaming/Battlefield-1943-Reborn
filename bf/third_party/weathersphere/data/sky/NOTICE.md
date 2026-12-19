# Night sky data

The Moon and star catalogue use public-domain astronomical data.

- `moon.jpg` — NASA Scientific Visualization Studio, [CGI Moon Kit](https://svs.gsfc.nasa.gov/4720), using Lunar Reconnaissance Orbiter Camera imagery. The source map was converted to RGB, resized to 1024 × 512 with Lanczos filtering and encoded as a quality-90 JPEG, retaining the sub-Earth point at the center.
- `stars.bin` — Yale Bright Star Catalogue, 5th revised edition. Equatorial positions were projected onto a 256 × 256 octahedral grid, retaining the brightest star in each occupied cell. Visual magnitudes were converted to relative flux. Fractional cell positions were quantized to eight bits per axis, and flux and B−V color index were stored as half-precision values. Missing B−V values were assigned 0.6.
