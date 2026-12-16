import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'bridge'))
from serial_bridge import Bridge, encode, frame

class Port:
    def __init__(self): self.packets=[]
    def write(self, packet): self.packets.append(packet)

class Tests(unittest.TestCase):
    def test_mouse(self):
        self.assertEqual(encode({'type':'mouse','dx':-3,'dy':5,'buttons':1}), frame(1, bytes([253,5,0,1])))
    def test_keyboard(self):
        self.assertEqual(len(encode({'type':'keyboard','keys':[4]})), 11)
    def test_reject(self):
        with self.assertRaises(ValueError): encode({'type':'mouse','dx':999})
    def test_release(self):
        p=Port(); b=Bridge(p); b.activate(); b.send({'type':'keyboard','keys':[4]}); b.send({'type':'release'})
        self.assertEqual(p.packets[-1], frame(3))
    def test_refresh(self):
        p=Port(); b=Bridge(p); b.activate(); b.send({'type':'keyboard','keys':[4]}); b.refresh()
        self.assertEqual(p.packets[-1], encode({'type':'keyboard','keys':[4]}))
    def test_deactivate_releases_and_blocks_refresh(self):
        p=Port(); b=Bridge(p); b.activate()
        b.send({'type':'mouse','buttons':1})
        b.send({'type':'keyboard','keys':[4]})
        b.deactivate()
        count=len(p.packets)
        b.refresh()
        self.assertEqual(len(p.packets), count)
        self.assertEqual(p.packets[-1], frame(3))
        self.assertEqual(b.mouse_buttons, 0)
        self.assertEqual(b.keyboard['keys'], [])
    def test_stale(self):
        p=Port(); b=Bridge(p); b.activate(); b.last_input-=2; b.refresh()
        self.assertFalse(b.enabled)
        self.assertEqual(p.packets[-1], frame(3))
    def test_timeout_forgets_held_state_before_reenable(self):
        p=Port(); b=Bridge(p); b.activate()
        b.send({'type':'mouse','buttons':1})
        b.send({'type':'keyboard','modifier':2,'keys':[26]})
        b.last_input-=2
        b.refresh()
        self.assertEqual(p.packets[-1],frame(3))
        p.packets.clear()
        b.activate()
        b.refresh()
        self.assertEqual(p.packets,[encode({'type':'keyboard'})])
    def test_send_checks_expiry_and_deactivation_under_lock(self):
        p=Port(); b=Bridge(p)
        key={'type':'keyboard','keys':[4]}
        b.send(key)
        self.assertEqual(p.packets,[])
        b.activate()
        b.last_input-=2
        b.send(key)
        self.assertFalse(b.enabled)
        self.assertEqual(p.packets,[frame(3)])
        b.activate()
        b.deactivate()
        b.send(key)
        self.assertEqual(p.packets,[frame(3),frame(3)])
    def test_failed_release_still_clears_state(self):
        p=Port(); b=Bridge(p); b.activate()
        b.send({'type':'keyboard','keys':[4]})
        p.write=lambda packet: 0
        with self.assertRaises(OSError):
            b.deactivate()
        self.assertFalse(b.enabled)
        self.assertEqual(b.keyboard['keys'],[])

if __name__=='__main__': unittest.main()
