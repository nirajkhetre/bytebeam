const functions = require('firebase-functions');
const admin = require('firebase-admin');
const { smarthome } = require('actions-on-google');
const util = require('util');

admin.initializeApp();
const db = admin.firestore();

// --------------------------------------------------------------------
// 1. MOCK OAUTH2 SERVER (For Account Linking)
// Google requires OAuth2. Since this is personal, we just hardcode it.
// --------------------------------------------------------------------

exports.fakeauth = functions.https.onRequest((req, res) => {
  const responseurl = util.format('%s?code=%s&state=%s',
    decodeURIComponent(req.query.redirect_uri),
    'xxxxxx', // hardcoded auth code
    req.query.state
  );
  console.log('Redirecting to:', responseurl);
  return res.redirect(responseurl);
});

exports.faketoken = functions.https.onRequest((req, res) => {
  const grantType = req.query.grant_type || req.body.grant_type;
  console.log('Token request:', grantType);
  
  res.status(200).send({
    token_type: 'bearer',
    access_token: '123access', // hardcoded access token
    refresh_token: '123refresh',
    expires_in: 3600 * 24 * 365 * 10 // 10 years
  });
});

// --------------------------------------------------------------------
// 2. GOOGLE SMART HOME FULFILLMENT
// --------------------------------------------------------------------

const app = smarthome();

// SYNC: Tell Google what devices we have
app.onSync((body) => {
  return {
    requestId: body.requestId,
    payload: {
      agentUserId: '123',
      devices: [
        {
          id: '1',
          type: 'action.devices.types.SWITCH',
          traits: ['action.devices.traits.OnOff'],
          name: { name: 'Relay 1' },
          willReportState: false,
        },
        {
          id: '2',
          type: 'action.devices.types.SWITCH',
          traits: ['action.devices.traits.OnOff'],
          name: { name: 'Relay 2' },
          willReportState: false,
        },
        {
          id: '3',
          type: 'action.devices.types.SWITCH',
          traits: ['action.devices.traits.OnOff'],
          name: { name: 'Relay 3' },
          willReportState: false,
        },
        {
          id: '4',
          type: 'action.devices.types.SWITCH',
          traits: ['action.devices.traits.OnOff'],
          name: { name: 'Relay 4' },
          willReportState: false,
        }
      ]
    }
  };
});

// QUERY: Tell Google the current ON/OFF state of devices
app.onQuery(async (body) => {
  const {devices} = body.inputs[0].payload;
  const payload = { devices: {} };

  // Fetch all devices from Firestore
  for (const device of devices) {
    const doc = await db.collection('devices').doc(device.id).get();
    const data = doc.exists ? doc.data() : { on: false };
    
    payload.devices[device.id] = {
      online: true,
      on: !!data.on,
    };
  }

  return {
    requestId: body.requestId,
    payload: payload,
  };
});

// EXECUTE: Handle "Turn on Relay 1" commands
app.onExecute(async (body) => {
  const {commands} = body.inputs[0].payload;
  const payload = { commands: [] };

  for (const command of commands) {
    for (const device of command.devices) {
      for (const execution of command.execution) {
        if (execution.command === 'action.devices.commands.OnOff') {
          const newState = execution.params.on;
          
          // Update Firestore
          await db.collection('devices').doc(device.id).set({
            on: newState,
            updatedAt: admin.firestore.FieldValue.serverTimestamp()
          });

          payload.commands.push({
            ids: [device.id],
            status: 'SUCCESS',
            states: {
              on: newState,
              online: true,
            },
          });
        }
      }
    }
  }

  return {
    requestId: body.requestId,
    payload: payload,
  };
});

app.onDisconnect((body, headers) => {
  console.log('User unlinked account');
  return {};
});

exports.smarthome = functions.https.onRequest(app);
