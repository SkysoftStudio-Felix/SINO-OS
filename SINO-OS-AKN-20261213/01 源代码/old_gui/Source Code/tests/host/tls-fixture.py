"""Ephemeral local PKI. Nothing here is installed into the release image."""
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization as ser
from cryptography.hazmat.primitives.asymmetric import ec, rsa
from datetime import datetime, timedelta, timezone
import base64, json

now = datetime.now(timezone.utc)
def key():
    return ec.generate_private_key(ec.SECP256R1())

def issue(name, public, signer, issuer, ca=False, expired=False):
    dn = lambda s: x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, s)])
    b = (x509.CertificateBuilder().subject_name(dn(name)).issuer_name(dn(issuer))
         .public_key(public).serial_number(x509.random_serial_number())
         .not_valid_before(now - timedelta(days=30))
         .not_valid_after(now + timedelta(days=-5 if expired else 30))
         .add_extension(x509.BasicConstraints(ca=ca,path_length=None),True))
    if not ca:
        b=b.add_extension(x509.SubjectAlternativeName([x509.DNSName(name)]),False)
    return b.sign(signer, hashes.SHA256())

root=key()
leaf=key()
ca=issue('QA root',root.public_key(),root,'QA root',True)
out={'root':base64.b64encode(ca.public_bytes(ser.Encoding.DER)).decode(),
     'key':leaf.private_bytes(ser.Encoding.PEM,ser.PrivateFormat.PKCS8,ser.NoEncryption()).decode()}
for label in ['valid','expired','unknown']:
    cert=issue('sino.test',leaf.public_key(),root if label!='unknown' else key(),
               'QA root' if label!='unknown' else 'Other root',expired=label=='expired')
    out[label]=cert.public_bytes(ser.Encoding.PEM).decode()
rkey=rsa.generate_private_key(public_exponent=65537,key_size=2048)
out['rsaKey']=rkey.private_bytes(ser.Encoding.PEM,ser.PrivateFormat.PKCS8,ser.NoEncryption()).decode()
out['rsa']=issue('sino.test',rkey.public_key(),root,'QA root').public_bytes(ser.Encoding.PEM).decode()
print(json.dumps(out))
