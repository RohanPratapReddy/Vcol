// Only for `npm start`: hands the WebSocket on to a `vcol app` that is running.
//   vcol app FOLDER --of hub --no-browser          prints http://127.0.0.1:PORT/#CODE
//   VCOL_APP=http://127.0.0.1:PORT npm start -- hub
//   then open http://127.0.0.1:4200/#CODE within 30 seconds
// The service accepts only its own Host and Origin, so both are rewritten here.
const target = process.env.VCOL_APP;
if (!target) console.warn('VCOL_APP is not set: the page will find no service.');

export default target
  ? { '/ws': { target, ws: true, changeOrigin: true, rewriteWsOrigin: true } }
  : {};
