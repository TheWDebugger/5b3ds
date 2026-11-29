// 3DS-specific patches, evaluated once after 5b.js has defined the game (top-level functions/lets are shared).
// Keep these tiny: the point is to leave 5b.js itself untouched.

// 1. Render at 400x225 (960 * 0.41667 = 400.0, 540 * 0.41667 = 225.0). The original picks a power-of-two ratio.
getPixelRatio = function (quality) { return 0.41667; };

// 2. The level-map border is the brushed-metal image clipped to "everything except a rounded rectangle".
//    The GPU backend has no arbitrary clip regions, so build the same picture once with destination-out instead
//    (draw the metal, punch the rounded hole out of it) and blit that cached canvas every frame.
let __lmBorder = null;
drawLevelMapBorder = function () {
  if (!__lmBorder || __lmBorder.width !== canvas.width || __lmBorder.height !== canvas.height) {
    const c = document.createElement('canvas');
    c.width = canvas.width;
    c.height = canvas.height;
    const x = c.getContext('2d');
    x.scale(pixelRatio, pixelRatio);
    x.drawImage(svgMenu2borderimg, 0, 0, cwidth, cheight);
    x.globalCompositeOperation = 'destination-out';
    x.fillStyle = '#000000';
    x.beginPath();
    x.moveTo(20, 38.75);
    x.quadraticCurveTo(20.6, 20.6, 38.75, 20);
    x.lineTo(921.25, 20);
    x.quadraticCurveTo(939.4, 20.6, 940, 38.75);
    x.lineTo(940, 501.25);
    x.quadraticCurveTo(939.4, 519.4, 921.25, 520);
    x.lineTo(38.75, 520);
    x.quadraticCurveTo(20.6, 519.4, 20, 501.25);
    x.lineTo(20, 38.75);
    x.closePath();
    x.fill();
    __lmBorder = c;
  }
  ctx.drawImage(__lmBorder, 0, 0, cwidth, cheight);
  ctx.drawImage(svgMenu2border, 0, 0, cwidth, cheight);

  drawMenu2_3Button(3, 587, 469, setQual);
  drawMenu2_3Button(2, 705, 469, toggleSound);
  drawMenu2_3Button(1, 823, 469, menu2Back);
};
